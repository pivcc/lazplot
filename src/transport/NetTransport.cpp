#include "transport/ITransport.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace lazplot {

namespace {

#ifdef _WIN32
using SockHandle = SOCKET;
constexpr SockHandle kInvalidSock = INVALID_SOCKET;

class WsaRefGuard {
public:
    WsaRefGuard() {
        std::lock_guard<std::mutex> lk(mu_);
        if (refs_ == 0) {
            WSADATA wsa{};
            if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
                ++refs_;
                ok_ = true;
            }
        } else {
            ++refs_;
            ok_ = true;
        }
    }
    ~WsaRefGuard() {
        if (!ok_) return;
        std::lock_guard<std::mutex> lk(mu_);
        if (refs_ > 0 && --refs_ == 0) {
            WSACleanup();
        }
    }
    WsaRefGuard(const WsaRefGuard &) = delete;
    WsaRefGuard &operator=(const WsaRefGuard &) = delete;
    WsaRefGuard(WsaRefGuard &&) = delete;
    WsaRefGuard &operator=(WsaRefGuard &&) = delete;

    bool ok() const noexcept { return ok_; }

private:
    bool ok_ = false;
    static std::mutex mu_;
    static int refs_;
};

std::mutex WsaRefGuard::mu_;
int WsaRefGuard::refs_ = 0;

void closeSocket(SockHandle s) noexcept {
    if (s != kInvalidSock) {
        closesocket(s);
    }
}

bool setNonBlocking(SockHandle s, bool nb) noexcept {
    u_long mode = nb ? 1u : 0u;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
}

int lastSockError() noexcept { return WSAGetLastError(); }

bool isWouldBlockOrInProgress(int err) noexcept {
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS || err == WSAEALREADY;
}

std::string sockErrStr(int err) {
    return "WSA error " + std::to_string(err);
}

#else
using SockHandle = int;
constexpr SockHandle kInvalidSock = -1;

struct WsaRefGuard {
    WsaRefGuard() = default;
    WsaRefGuard(const WsaRefGuard &) = delete;
    WsaRefGuard &operator=(const WsaRefGuard &) = delete;
    bool ok() const noexcept { return true; }
};

void setSockCloExec(int fd) noexcept {
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFD);
        if (flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
}

void closeSocket(SockHandle s) noexcept {
    if (s != kInvalidSock) {
        ::close(s);
    }
}

bool setNonBlocking(SockHandle s, bool nb) noexcept {
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    if (nb) flags |= O_NONBLOCK;
    else flags &= ~O_NONBLOCK;
    return fcntl(s, F_SETFL, flags) == 0;
}

int lastSockError() noexcept { return errno; }

bool isWouldBlockOrInProgress(int err) noexcept {
    return err == EINPROGRESS || err == EWOULDBLOCK || err == EAGAIN;
}

std::string sockErrStr(int err) {
    return std::string(std::strerror(err));
}
#endif

// ============================================================================
// TCP Client Transport
// - Win32: WSAEventSelect + WSAWaitForMultipleEvents({sockEvent_, stopEvent_})
//   (avoids Win7/Win10<2004 WSAPoll connect-refused hang & gives <1ms close wakeup)
// - POSIX: non-blocking connect + poll({sock, wakePipe}) + MSG_NOSIGNAL/SO_NOSIGPIPE
// ============================================================================
class TcpClientTransport final : public ITransport {
public:
    explicit TcpClientTransport(const TcpClientConfig &cfg) : cfg_(cfg) {}

    ~TcpClientTransport() override { close(); }

    bool open(std::string *errOut) override {
        std::lock_guard<std::mutex> ol(openMu_);
        close();
        if (!wsa_.ok()) {
            if (errOut) *errOut = "Winsock2 initialization failed";
            return false;
        }
        if (cfg_.host.empty() || cfg_.port == 0) {
            if (errOut) *errOut = "Invalid TCP host or port";
            return false;
        }

        // Clear closing flag before DNS lookup so a concurrent close() during getaddrinfo() is observed
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            closing_.store(false, std::memory_order_release);
        }

        struct addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_protocol = IPPROTO_TCP;

        std::string portStr = std::to_string(cfg_.port);
        struct addrinfo *res = nullptr;
        int gai = getaddrinfo(cfg_.host.c_str(), portStr.c_str(), &hints, &res);
        if (gai != 0 || !res) {
            if (errOut) *errOut = "Failed to resolve host '" + cfg_.host + "'";
            return false;
        }

        // Hold connectMu_ across the connect wait loop (lock order: openMu_ -> connectMu_ -> rxMu_ -> txMu_ -> wakeMu_)
        // so close() Phase 1 can signal wakeup immediately via wakeMu_, while close() Phase 2 waits on connectMu_
        // before closing stopEvent_ / wakePipe FDs.
        std::lock_guard<std::mutex> cl(connectMu_);
#ifdef _WIN32
        WSAEVENT localStopEv = WSA_INVALID_EVENT;
#else
        int localWakeFd = -1;
#endif
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (closing_.load(std::memory_order_acquire)) {
                freeaddrinfo(res);
                if (errOut) *errOut = "TCP connect cancelled";
                return false;
            }
#ifdef _WIN32
            if (stopEvent_ == WSA_INVALID_EVENT || stopEvent_ == nullptr) {
                stopEvent_ = WSACreateEvent();
            }
            if (stopEvent_ != WSA_INVALID_EVENT && stopEvent_ != nullptr) {
                WSAResetEvent(stopEvent_);
            }
            localStopEv = stopEvent_;
#else
            int wp[2] = {-1, -1};
            if (pipe(wp) == 0) {
                setSockCloExec(wp[0]);
                setSockCloExec(wp[1]);
                fcntl(wp[0], F_SETFL, O_NONBLOCK);
                fcntl(wp[1], F_SETFL, O_NONBLOCK);
                wakeReadFd_ = wp[0];
                wakeWriteFd_ = wp[1];
                localWakeFd = wakeReadFd_;
            }
#endif
        }

        SockHandle connected = kInvalidSock;
#ifdef _WIN32
        WSAEVENT connectedEv = WSA_INVALID_EVENT;
#endif
        std::string lastErr;
        const int totalTimeoutMs = std::clamp(cfg_.connectTimeoutMs, 100, 15000);
        // Single shared deadline across all resolved addrinfo entries (no N * timeout explosion)
        const auto totalDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(totalTimeoutMs);

        for (struct addrinfo *ai = res; ai != nullptr && !closing_.load(std::memory_order_acquire); ai = ai->ai_next) {
            if (std::chrono::steady_clock::now() >= totalDeadline) {
                lastErr = "TCP connect timed out";
                break;
            }

            SockHandle s = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (s == kInvalidSock) {
                lastErr = sockErrStr(lastSockError());
                continue;
            }
#ifndef _WIN32
            setSockCloExec(s);
#endif
            setNonBlocking(s, true);

#ifdef SO_NOSIGPIPE
            int one = 1;
            setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

#ifdef _WIN32
            WSAEVENT ev = WSACreateEvent();
            if (ev == WSA_INVALID_EVENT) {
                lastErr = "WSACreateEvent failed";
                closeSocket(s);
                continue;
            }
            WSAEventSelect(s, ev, FD_CONNECT);

            int rc = ::connect(s, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
            bool ok = false;
            if (rc == 0) {
                ok = true;
            } else {
                int err = lastSockError();
                if (!isWouldBlockOrInProgress(err)) {
                    lastErr = sockErrStr(err);
                } else {
                    auto now = std::chrono::steady_clock::now();
                    DWORD remMs = (now < totalDeadline)
                                      ? static_cast<DWORD>(std::chrono::duration_cast<std::chrono::milliseconds>(totalDeadline - now).count())
                                      : 1u;
                    WSAEVENT waits[2] = {ev, localStopEv};
                    DWORD nWaits = (localStopEv != WSA_INVALID_EVENT && localStopEv != nullptr) ? 2u : 1u;
                    DWORD w = WSAWaitForMultipleEvents(nWaits, waits, FALSE, remMs, FALSE);
                    if (w == WSA_WAIT_EVENT_0) {
                        WSANETWORKEVENTS ne{};
                        if (WSAEnumNetworkEvents(s, ev, &ne) == 0 && (ne.lNetworkEvents & FD_CONNECT)) {
                            if (ne.iErrorCode[FD_CONNECT_BIT] == 0) {
                                ok = true;
                            } else {
                                lastErr = sockErrStr(ne.iErrorCode[FD_CONNECT_BIT]);
                            }
                        } else {
                            lastErr = sockErrStr(lastSockError());
                        }
                    } else if (nWaits == 2u && w == WSA_WAIT_EVENT_0 + 1) {
                        lastErr = "TCP connect cancelled";
                    } else {
                        lastErr = "TCP connect timed out";
                    }
                }
            }

            if (ok && !closing_.load(std::memory_order_acquire)) {
                // sockEvent_ is owned exclusively by read() (FD_READ | FD_CLOSE); write() uses select().
                WSAEventSelect(s, ev, FD_READ | FD_CLOSE);
                connected = s;
                connectedEv = ev;
                break;
            }
            WSAEventSelect(s, nullptr, 0);
            WSACloseEvent(ev);
            closeSocket(s);
#else
            int rc = ::connect(s, ai->ai_addr, static_cast<socklen_t>(ai->ai_addrlen));
            bool ok = false;
            if (rc == 0) {
                ok = true;
            } else {
                int err = lastSockError();
                if (!isWouldBlockOrInProgress(err)) {
                    lastErr = sockErrStr(err);
                } else {
                    while (!closing_.load(std::memory_order_acquire)) {
                        auto now = std::chrono::steady_clock::now();
                        if (now >= totalDeadline) {
                            lastErr = "TCP connect timed out";
                            break;
                        }
                        int remMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(totalDeadline - now).count());
                        struct pollfd pfds[2]{};
                        pfds[0].fd = s;
                        pfds[0].events = POLLOUT;
                        nfds_t nfds = 1;
                        if (localWakeFd >= 0) {
                            pfds[1].fd = localWakeFd;
                            pfds[1].events = POLLIN;
                            nfds = 2;
                        }
                        int prc = ::poll(pfds, nfds, std::max(1, remMs));
                        if (prc < 0) {
                            if (errno == EINTR) continue;
                            lastErr = sockErrStr(lastSockError());
                            break;
                        }
                        if (prc == 0) continue;
                        if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
                            lastErr = "TCP connect cancelled";
                            break;
                        }
                        if (pfds[0].revents == 0) continue;
                        int soErr = 0;
                        socklen_t soLen = sizeof(soErr);
                        if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&soErr), &soLen) != 0 || soErr != 0) {
                            lastErr = sockErrStr(soErr != 0 ? soErr : lastSockError());
                            break;
                        }
                        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                            lastErr = "TCP connect failed";
                            break;
                        }
                        ok = true;
                        break;
                    }
                }
            }

            if (ok && !closing_.load(std::memory_order_acquire)) {
                connected = s;
                break;
            }
            closeSocket(s);
#endif
        }

        freeaddrinfo(res);

        if (connected == kInvalidSock) {
            cleanupWakeOnly();
            if (errOut) *errOut = lastErr.empty() ? "TCP connect cancelled" : ("TCP connect failed: " + lastErr);
            return false;
        }

        int nodelay = 1;
        setsockopt(connected, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));

        {
            std::lock_guard<std::mutex> rl(rxMu_);
            std::lock_guard<std::mutex> wl(txMu_);
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (closing_.load(std::memory_order_acquire)) {
#ifdef _WIN32
                WSAEventSelect(connected, nullptr, 0);
                if (connectedEv != WSA_INVALID_EVENT) WSACloseEvent(connectedEv);
#endif
                closeSocket(connected);
                if (errOut) *errOut = "TCP connect cancelled";
                return false;
            }
            sock_ = connected;
#ifdef _WIN32
            sockEvent_ = connectedEv;
#endif
            open_.store(true, std::memory_order_release);
        }
        return true;
    }

    void close() override {
        // Phase 1: signal stop wakeup under wakeMu_ (never held across blocking IO)
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            closing_.store(true, std::memory_order_release);
            open_.store(false, std::memory_order_release);
#ifdef _WIN32
            if (stopEvent_ != WSA_INVALID_EVENT && stopEvent_ != nullptr) {
                WSASetEvent(stopEvent_);
            }
            if (sock_ != kInvalidSock) {
                shutdown(sock_, SD_BOTH);
            }
#else
            if (wakeWriteFd_ >= 0) {
                uint8_t b = 1;
                ssize_t ignored = ::write(wakeWriteFd_, &b, 1);
                (void)ignored;
            }
            if (sock_ != kInvalidSock) {
                shutdown(sock_, SHUT_RDWR);
            }
#endif
        }

        // Phase 2: wait for any in-flight connect/read/write to finish, then tear down socket + wakeup handles
        std::lock_guard<std::mutex> cl(connectMu_);
        std::lock_guard<std::mutex> rl(rxMu_);
        std::lock_guard<std::mutex> wl(txMu_);
        std::lock_guard<std::mutex> kl(wakeMu_);
#ifdef _WIN32
        if (sock_ != kInvalidSock) {
            WSAEventSelect(sock_, nullptr, 0);
            closeSocket(sock_);
            sock_ = kInvalidSock;
        }
        if (sockEvent_ != WSA_INVALID_EVENT && sockEvent_ != nullptr) {
            WSACloseEvent(sockEvent_);
            sockEvent_ = WSA_INVALID_EVENT;
        }
        if (stopEvent_ != WSA_INVALID_EVENT && stopEvent_ != nullptr) {
            WSACloseEvent(stopEvent_);
            stopEvent_ = WSA_INVALID_EVENT;
        }
#else
        if (sock_ != kInvalidSock) {
            closeSocket(sock_);
            sock_ = kInvalidSock;
        }
        if (wakeReadFd_ >= 0) { ::close(wakeReadFd_); wakeReadFd_ = -1; }
        if (wakeWriteFd_ >= 0) { ::close(wakeWriteFd_); wakeWriteFd_ = -1; }
#endif
    }

    bool isOpen() const noexcept override {
        return open_.load(std::memory_order_acquire);
    }

    int read(uint8_t *buf, size_t maxLen, int timeoutMs, std::string *errOut) override {
        if (!buf || maxLen == 0) return 0;
        std::lock_guard<std::mutex> rl(rxMu_);
        SockHandle s = kInvalidSock;
#ifdef _WIN32
        WSAEVENT sockEv = WSA_INVALID_EVENT;
        WSAEVENT stopEv = WSA_INVALID_EVENT;
#else
        int wakeFd = -1;
#endif
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (sock_ == kInvalidSock || closing_.load(std::memory_order_acquire)) return -1;
            s = sock_;
#ifdef _WIN32
            sockEv = sockEvent_;
            stopEv = stopEvent_;
#else
            wakeFd = wakeReadFd_;
#endif
        }

        const int waitMs = std::max(1, timeoutMs);
#ifdef _WIN32
        // Attempt immediate non-blocking recv first (in case FD_READ was already edge-triggered)
        int n0 = ::recv(s, reinterpret_cast<char *>(buf), static_cast<int>(std::min<size_t>(maxLen, 65536)), 0);
        if (n0 > 0) return n0;
        if (n0 == 0) {
            if (errOut) *errOut = "TCP peer closed connection";
            return -1;
        }
        int e0 = lastSockError();
        if (!isWouldBlockOrInProgress(e0)) {
            if (closing_.load(std::memory_order_acquire)) return -1;
            if (errOut) *errOut = "TCP recv error: " + sockErrStr(e0);
            return -1;
        }

        WSAEVENT waits[2] = {sockEv, stopEv};
        DWORD w = WSAWaitForMultipleEvents(2, waits, FALSE, static_cast<DWORD>(waitMs), FALSE);
        if (w == WSA_WAIT_TIMEOUT) return 0;
        if (w == WSA_WAIT_EVENT_0 + 1 || closing_.load(std::memory_order_acquire)) return -1;
        if (w != WSA_WAIT_EVENT_0) {
            if (errOut) *errOut = "TCP wait error: " + sockErrStr(lastSockError());
            return -1;
        }

        WSANETWORKEVENTS ne{};
        WSAEnumNetworkEvents(s, sockEv, &ne);
        int n = ::recv(s, reinterpret_cast<char *>(buf), static_cast<int>(std::min<size_t>(maxLen, 65536)), 0);
        if (n > 0) return n;
        if (n == 0) {
            if (errOut) *errOut = "TCP peer closed connection";
            return -1;
        }
        int e = lastSockError();
        if (isWouldBlockOrInProgress(e)) {
            if (ne.lNetworkEvents & FD_CLOSE) {
                if (errOut) *errOut = "TCP peer closed connection";
                return -1;
            }
            return 0;
        }
        if (closing_.load(std::memory_order_acquire)) return -1;
        if (errOut) *errOut = "TCP recv error: " + sockErrStr(e);
        return -1;
#else
        struct pollfd pfds[2]{};
        pfds[0].fd = s;
        pfds[0].events = POLLIN;
        nfds_t nfds = 1;
        if (wakeFd >= 0) {
            pfds[1].fd = wakeFd;
            pfds[1].events = POLLIN;
            nfds = 2;
        }
        int prc = ::poll(pfds, nfds, waitMs);
        if (prc < 0) {
            if (errno == EINTR) return 0;
            if (errOut) *errOut = "TCP poll error: " + sockErrStr(lastSockError());
            return -1;
        }
        if (prc == 0) return 0;
        if (nfds == 2 && (pfds[1].revents & POLLIN)) return -1;
        if (pfds[0].revents & (POLLERR | POLLNVAL)) {
            if (errOut) *errOut = "TCP socket error";
            return -1;
        }

        while (true) {
            ssize_t n = ::recv(s, reinterpret_cast<char *>(buf), std::min<size_t>(maxLen, 65536), 0);
            if (n > 0) return static_cast<int>(n);
            if (n == 0) {
                if (errOut) *errOut = "TCP peer closed connection";
                return -1;
            }
            int e = lastSockError();
            if (e == EINTR) continue;
            if (isWouldBlockOrInProgress(e)) return 0;
            if (closing_.load(std::memory_order_acquire)) return -1;
            if (errOut) *errOut = "TCP recv error: " + sockErrStr(e);
            return -1;
        }
#endif
    }

    int write(const uint8_t *data, size_t len, std::string *errOut) override {
        if (!data || len == 0) return 0;
        std::lock_guard<std::mutex> wl(txMu_);
        SockHandle s = kInvalidSock;
#ifndef _WIN32
        int wakeFd = -1;
#endif
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (sock_ == kInvalidSock || closing_.load(std::memory_order_acquire)) {
                if (errOut) *errOut = "TCP socket is closed";
                return -1;
            }
            s = sock_;
#ifndef _WIN32
            wakeFd = wakeReadFd_;
#endif
        }

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        while (!closing_.load(std::memory_order_acquire)) {
            int flags = 0;
#ifdef MSG_NOSIGNAL
            flags |= MSG_NOSIGNAL;
#endif
            int w = static_cast<int>(::send(s, reinterpret_cast<const char *>(data),
                                            static_cast<int>(std::min<size_t>(len, 65536)), flags));
            if (w > 0) return w;
            if (w == 0) return -1;
            int e = lastSockError();
#ifndef _WIN32
            if (e == EINTR) continue;
#endif
            if (!isWouldBlockOrInProgress(e)) {
                if (errOut) *errOut = "TCP send error: " + sockErrStr(e);
                return -1;
            }
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                if (errOut) *errOut = "TCP send timeout";
                return -1;
            }
            int remMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
#ifdef _WIN32
            // Use short-timeout select() on writability so write() never steals FD_READ/FD_CLOSE from read().
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            int sliceMs = std::clamp(remMs, 1, 20);
            timeval tv{};
            tv.tv_sec = sliceMs / 1000;
            tv.tv_usec = (sliceMs % 1000) * 1000;
            int src = ::select(0, nullptr, &wfds, nullptr, &tv);
            if (src == SOCKET_ERROR) {
                if (closing_.load(std::memory_order_acquire)) break;
                if (errOut) *errOut = "TCP select error: " + sockErrStr(lastSockError());
                return -1;
            }
#else
            struct pollfd pfds[2]{};
            pfds[0].fd = s;
            pfds[0].events = POLLOUT;
            nfds_t nfds = 1;
            if (wakeFd >= 0) {
                pfds[1].fd = wakeFd;
                pfds[1].events = POLLIN;
                nfds = 2;
            }
            int prc = ::poll(pfds, nfds, std::clamp(remMs, 1, 100));
            if (prc > 0 && nfds == 2 && (pfds[1].revents & POLLIN)) break;
#endif
        }
        if (errOut) *errOut = "TCP socket closed";
        return -1;
    }

    std::string description() const override {
        return "TCP (" + cfg_.host + ":" + std::to_string(cfg_.port) + ")";
    }

private:
    void cleanupWakeOnly() noexcept {
        std::lock_guard<std::mutex> kl(wakeMu_);
#ifdef _WIN32
        if (stopEvent_ != WSA_INVALID_EVENT && stopEvent_ != nullptr) {
            WSACloseEvent(stopEvent_);
            stopEvent_ = WSA_INVALID_EVENT;
        }
#else
        if (wakeReadFd_ >= 0) { ::close(wakeReadFd_); wakeReadFd_ = -1; }
        if (wakeWriteFd_ >= 0) { ::close(wakeWriteFd_); wakeWriteFd_ = -1; }
#endif
    }

    WsaRefGuard wsa_;
    TcpClientConfig cfg_;
    std::mutex openMu_;
    std::mutex connectMu_;
    std::mutex rxMu_;
    std::mutex txMu_;
    std::mutex wakeMu_;
    SockHandle sock_ = kInvalidSock;
#ifdef _WIN32
    WSAEVENT sockEvent_ = WSA_INVALID_EVENT;
    WSAEVENT stopEvent_ = WSA_INVALID_EVENT;
#else
    int wakeReadFd_ = -1;
    int wakeWriteFd_ = -1;
#endif
    std::atomic<bool> open_{false};
    std::atomic<bool> closing_{false};
};

// ============================================================================
// UDP Listener / Peer Transport (SO_REUSEADDR + 64 KB datagram buffer + <1ms wakeup)
// ============================================================================
class UdpTransport final : public ITransport {
public:
    explicit UdpTransport(const UdpConfig &cfg) : cfg_(cfg) {}

    ~UdpTransport() override { close(); }

    bool open(std::string *errOut) override {
        std::lock_guard<std::mutex> ol(openMu_);
        close();
        if (!wsa_.ok()) {
            if (errOut) *errOut = "Winsock2 initialization failed";
            return false;
        }

        // Resolve bind address (IPv4 or IPv6)
        struct addrinfo bHints{};
        bHints.ai_family = AF_INET;
        bHints.ai_socktype = SOCK_DGRAM;
        bHints.ai_flags = AI_PASSIVE;
        const char *bindNode = (cfg_.bindAddress.empty() || cfg_.bindAddress == "0.0.0.0") ? nullptr : cfg_.bindAddress.c_str();
        if (bindNode && cfg_.bindAddress.find(':') != std::string::npos) {
            bHints.ai_family = AF_INET6;
        }
        std::string bindPortStr = std::to_string(cfg_.listenPort);
        struct addrinfo *bRes = nullptr;
        if (getaddrinfo(bindNode, bindPortStr.c_str(), &bHints, &bRes) != 0 || !bRes) {
            if (errOut) *errOut = "Invalid UDP bind address: '" + cfg_.bindAddress + "'";
            return false;
        }

        SockHandle s = ::socket(bRes->ai_family, bRes->ai_socktype, bRes->ai_protocol);
        if (s == kInvalidSock) {
            int e = lastSockError();
            freeaddrinfo(bRes);
            if (errOut) *errOut = "UDP socket creation failed: " + sockErrStr(e);
            return false;
        }
#ifndef _WIN32
        setSockCloExec(s);
#endif

        int reuse = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
        int rcvBuf = 262144;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char *>(&rcvBuf), sizeof(rcvBuf));
        setNonBlocking(s, true);

#ifdef _WIN32
        // Prevent Windows ICMP Port Unreachable from turning subsequent recvfrom() into WSAECONNRESET
        BOOL newBehavior = FALSE;
        DWORD bytesReturned = 0;
        WSAIoctl(s, SIO_UDP_CONNRESET, &newBehavior, sizeof(newBehavior), nullptr, 0, &bytesReturned, nullptr, nullptr);
#endif

        if (::bind(s, bRes->ai_addr, static_cast<int>(bRes->ai_addrlen)) != 0) {
            int e = lastSockError();
            freeaddrinfo(bRes);
            closeSocket(s);
            if (errOut) *errOut = "UDP bind port " + std::to_string(cfg_.listenPort) + " failed: " + sockErrStr(e);
            return false;
        }
        int boundFamily = bRes->ai_family;
        freeaddrinfo(bRes);

        // Resolve optional peer target strictly (fail loudly if configured peerHost cannot be resolved)
        sockaddr_storage resolvedPeer{};
        socklen_t resolvedPeerLen = 0;
        bool havePeer = false;
        if (!cfg_.peerHost.empty() && cfg_.peerPort > 0) {
            struct addrinfo pHints{};
            pHints.ai_family = boundFamily;
            pHints.ai_socktype = SOCK_DGRAM;
            struct addrinfo *pRes = nullptr;
            std::string pStr = std::to_string(cfg_.peerPort);
            if (getaddrinfo(cfg_.peerHost.c_str(), pStr.c_str(), &pHints, &pRes) != 0 || !pRes) {
                closeSocket(s);
                if (errOut) *errOut = "Failed to resolve UDP peer '" + cfg_.peerHost + ":" + pStr + "'";
                return false;
            }
            std::memcpy(&resolvedPeer, pRes->ai_addr, pRes->ai_addrlen);
            resolvedPeerLen = static_cast<socklen_t>(pRes->ai_addrlen);
            havePeer = true;
            freeaddrinfo(pRes);
        }

        // Query actual bound port (useful for ephemeral port 0 in tests)
        uint16_t actualPort = cfg_.listenPort;
        sockaddr_storage actual{};
        socklen_t actualLen = sizeof(actual);
        if (getsockname(s, reinterpret_cast<sockaddr *>(&actual), &actualLen) == 0) {
            if (actual.ss_family == AF_INET) {
                actualPort = ntohs(reinterpret_cast<sockaddr_in *>(&actual)->sin_port);
            } else if (actual.ss_family == AF_INET6) {
                actualPort = ntohs(reinterpret_cast<sockaddr_in6 *>(&actual)->sin6_port);
            }
        }

#ifdef _WIN32
        WSAEVENT sEv = WSACreateEvent();
        WSAEVENT stEv = WSACreateEvent();
        if (sEv == WSA_INVALID_EVENT || stEv == WSA_INVALID_EVENT) {
            if (sEv != WSA_INVALID_EVENT) WSACloseEvent(sEv);
            if (stEv != WSA_INVALID_EVENT) WSACloseEvent(stEv);
            closeSocket(s);
            if (errOut) *errOut = "WSACreateEvent failed for UDP";
            return false;
        }
        WSAEventSelect(s, sEv, FD_READ);
#else
        int wp[2] = {-1, -1};
        if (pipe(wp) == 0) {
            setSockCloExec(wp[0]);
            setSockCloExec(wp[1]);
            fcntl(wp[0], F_SETFL, O_NONBLOCK);
            fcntl(wp[1], F_SETFL, O_NONBLOCK);
        }
#endif

        {
            std::lock_guard<std::mutex> rl(rxMu_);
            std::lock_guard<std::mutex> wl(txMu_);
            std::lock_guard<std::mutex> pl(peerMu_);
            std::lock_guard<std::mutex> kl(wakeMu_);
            sock_ = s;
#ifdef _WIN32
            sockEvent_ = sEv;
            stopEvent_ = stEv;
#else
            wakeReadFd_ = wp[0];
            wakeWriteFd_ = wp[1];
#endif
            peerAddr_ = resolvedPeer;
            peerAddrLen_ = resolvedPeerLen;
            hasPeer_ = havePeer;
            hasLastSender_ = false;
            lastSenderLen_ = 0;
            dgramOffset_ = 0;
            dgramLen_ = 0;
            boundPort_.store(actualPort, std::memory_order_release);
            closing_.store(false, std::memory_order_release);
            open_.store(true, std::memory_order_release);
        }
        return true;
    }

    void close() override {
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            closing_.store(true, std::memory_order_release);
            open_.store(false, std::memory_order_release);
#ifdef _WIN32
            if (stopEvent_ != WSA_INVALID_EVENT && stopEvent_ != nullptr) {
                WSASetEvent(stopEvent_);
            }
#else
            if (wakeWriteFd_ >= 0) {
                uint8_t b = 1;
                ssize_t ignored = ::write(wakeWriteFd_, &b, 1);
                (void)ignored;
            }
#endif
        }

        std::lock_guard<std::mutex> rl(rxMu_);
        std::lock_guard<std::mutex> wl(txMu_);
        std::lock_guard<std::mutex> pl(peerMu_);
        std::lock_guard<std::mutex> kl(wakeMu_);
#ifdef _WIN32
        if (sock_ != kInvalidSock) {
            WSAEventSelect(sock_, nullptr, 0);
            closeSocket(sock_);
            sock_ = kInvalidSock;
        }
        if (sockEvent_ != WSA_INVALID_EVENT && sockEvent_ != nullptr) {
            WSACloseEvent(sockEvent_);
            sockEvent_ = WSA_INVALID_EVENT;
        }
        if (stopEvent_ != WSA_INVALID_EVENT && stopEvent_ != nullptr) {
            WSACloseEvent(stopEvent_);
            stopEvent_ = WSA_INVALID_EVENT;
        }
#else
        if (sock_ != kInvalidSock) {
            closeSocket(sock_);
            sock_ = kInvalidSock;
        }
        if (wakeReadFd_ >= 0) { ::close(wakeReadFd_); wakeReadFd_ = -1; }
        if (wakeWriteFd_ >= 0) { ::close(wakeWriteFd_); wakeWriteFd_ = -1; }
#endif
        hasLastSender_ = false;
        dgramOffset_ = 0;
        dgramLen_ = 0;
    }

    bool isOpen() const noexcept override {
        return open_.load(std::memory_order_acquire);
    }

    int read(uint8_t *buf, size_t maxLen, int timeoutMs, std::string *errOut) override {
        if (!buf || maxLen == 0) return 0;
        std::lock_guard<std::mutex> rl(rxMu_);
        SockHandle s = kInvalidSock;
#ifdef _WIN32
        WSAEVENT sockEv = WSA_INVALID_EVENT;
        WSAEVENT stopEv = WSA_INVALID_EVENT;
#else
        int wakeFd = -1;
#endif
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (sock_ == kInvalidSock || closing_.load(std::memory_order_acquire)) return -1;
            s = sock_;
#ifdef _WIN32
            sockEv = sockEvent_;
            stopEv = stopEvent_;
#else
            wakeFd = wakeReadFd_;
#endif
        }

        // Drain any leftover slice from a previously received large datagram (> maxLen)
        if (dgramOffset_ < dgramLen_) {
            size_t take = std::min(maxLen, dgramLen_ - dgramOffset_);
            std::memcpy(buf, dgramBuf_.data() + dgramOffset_, take);
            dgramOffset_ += take;
            if (dgramOffset_ >= dgramLen_) {
                dgramOffset_ = 0;
                dgramLen_ = 0;
            }
            return static_cast<int>(take);
        }

        if (dgramBuf_.size() < 65536) dgramBuf_.resize(65536);

        auto tryRecvDgram = [&]() -> int {
            sockaddr_storage sender{};
            socklen_t senderLen = sizeof(sender);
            while (true) {
                int n = static_cast<int>(::recvfrom(s, reinterpret_cast<char *>(dgramBuf_.data()), 65536, 0,
                                                    reinterpret_cast<sockaddr *>(&sender), &senderLen));
                if (n > 0) {
                    {
                        std::lock_guard<std::mutex> pl(peerMu_);
                        if (!hasPeer_) {
                            lastSender_ = sender;
                            lastSenderLen_ = senderLen;
                            hasLastSender_ = true;
                        }
                    }
                    size_t take = std::min<size_t>(maxLen, static_cast<size_t>(n));
                    std::memcpy(buf, dgramBuf_.data(), take);
                    if (static_cast<size_t>(n) > take) {
                        dgramOffset_ = take;
                        dgramLen_ = static_cast<size_t>(n);
                    }
                    return static_cast<int>(take);
                }
                if (n == 0) return 0;
                int e = lastSockError();
#ifndef _WIN32
                if (e == EINTR) continue;
#endif
                if (isWouldBlockOrInProgress(e)) return -2; // would block
#ifdef _WIN32
                if (e == WSAECONNRESET) return 0;
#endif
                if (closing_.load(std::memory_order_acquire)) return -1;
                if (errOut) *errOut = "UDP recvfrom error: " + sockErrStr(e);
                return -1;
            }
        };

        int waitMs = std::max(1, timeoutMs);
#ifdef _WIN32
        int r0 = tryRecvDgram();
        if (r0 != -2) return r0;

        WSAEVENT waits[2] = {sockEv, stopEv};
        DWORD w = WSAWaitForMultipleEvents(2, waits, FALSE, static_cast<DWORD>(waitMs), FALSE);
        if (w == WSA_WAIT_TIMEOUT) return 0;
        if (w == WSA_WAIT_EVENT_0 + 1 || closing_.load(std::memory_order_acquire)) return -1;
        if (w != WSA_WAIT_EVENT_0) {
            if (errOut) *errOut = "UDP wait error: " + sockErrStr(lastSockError());
            return -1;
        }
        WSANETWORKEVENTS ne{};
        WSAEnumNetworkEvents(s, sockEv, &ne);
        int r1 = tryRecvDgram();
        return (r1 == -2) ? 0 : r1;
#else
        struct pollfd pfds[2]{};
        pfds[0].fd = s;
        pfds[0].events = POLLIN;
        nfds_t nfds = 1;
        if (wakeFd >= 0) {
            pfds[1].fd = wakeFd;
            pfds[1].events = POLLIN;
            nfds = 2;
        }
        int prc = ::poll(pfds, nfds, waitMs);
        if (prc < 0) {
            if (errno == EINTR) return 0;
            if (errOut) *errOut = "UDP poll error: " + sockErrStr(lastSockError());
            return -1;
        }
        if (prc == 0) return 0;
        if (nfds == 2 && (pfds[1].revents & POLLIN)) return -1;
        int r1 = tryRecvDgram();
        return (r1 == -2) ? 0 : r1;
#endif
    }

    int write(const uint8_t *data, size_t len, std::string *errOut) override {
        if (!data || len == 0) return 0;
        std::lock_guard<std::mutex> wl(txMu_);
        SockHandle s = kInvalidSock;
#ifndef _WIN32
        int wakeFd = -1;
#endif
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (sock_ == kInvalidSock || closing_.load(std::memory_order_acquire)) {
                if (errOut) *errOut = "UDP socket is closed";
                return -1;
            }
            s = sock_;
#ifndef _WIN32
            wakeFd = wakeReadFd_;
#endif
        }

        sockaddr_storage dst{};
        socklen_t dstLen = 0;
        {
            std::lock_guard<std::mutex> pl(peerMu_);
            if (hasPeer_) {
                dst = peerAddr_;
                dstLen = peerAddrLen_;
            } else if (hasLastSender_) {
                dst = lastSender_;
                dstLen = lastSenderLen_;
            }
        }
        if (dstLen == 0) {
            if (errOut) *errOut = "UDP peer address not configured (and no packet received yet)";
            return -1;
        }

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
        while (!closing_.load(std::memory_order_acquire)) {
            int w = static_cast<int>(::sendto(s, reinterpret_cast<const char *>(data),
                                              static_cast<int>(std::min<size_t>(len, 65507)), 0,
                                              reinterpret_cast<const sockaddr *>(&dst), dstLen));
            if (w >= 0) return w;
            int e = lastSockError();
#ifndef _WIN32
            if (e == EINTR) continue;
#endif
            if (!isWouldBlockOrInProgress(e)) {
                if (errOut) *errOut = "UDP sendto error: " + sockErrStr(e);
                return -1;
            }
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                if (errOut) *errOut = "UDP sendto timeout";
                return -1;
            }
            int remMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
#ifdef _WIN32
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            int sliceMs = std::clamp(remMs, 1, 20);
            timeval tv{};
            tv.tv_sec = sliceMs / 1000;
            tv.tv_usec = (sliceMs % 1000) * 1000;
            int src = ::select(0, nullptr, &wfds, nullptr, &tv);
            if (src == SOCKET_ERROR) {
                if (closing_.load(std::memory_order_acquire)) break;
                if (errOut) *errOut = "UDP select error: " + sockErrStr(lastSockError());
                return -1;
            }
#else
            struct pollfd pfds[2]{};
            pfds[0].fd = s;
            pfds[0].events = POLLOUT;
            nfds_t nfds = 1;
            if (wakeFd >= 0) {
                pfds[1].fd = wakeFd;
                pfds[1].events = POLLIN;
                nfds = 2;
            }
            int prc = ::poll(pfds, nfds, std::clamp(remMs, 1, 50));
            if (prc > 0 && nfds == 2 && (pfds[1].revents & POLLIN)) break;
#endif
        }
        if (errOut) *errOut = "UDP socket closed";
        return -1;
    }

    std::string description() const override {
        uint16_t bp = boundPort_.load(std::memory_order_acquire);
        std::string s = "UDP (:" + std::to_string(bp ? bp : cfg_.listenPort);
        if (!cfg_.peerHost.empty() && cfg_.peerPort > 0) {
            s += " -> " + cfg_.peerHost + ":" + std::to_string(cfg_.peerPort);
        }
        s += ")";
        return s;
    }

private:
    WsaRefGuard wsa_;
    UdpConfig cfg_;
    std::atomic<uint16_t> boundPort_{0};
    std::mutex openMu_;
    std::mutex rxMu_;
    std::mutex txMu_;
    std::mutex peerMu_;
    std::mutex wakeMu_;
    SockHandle sock_ = kInvalidSock;
#ifdef _WIN32
    WSAEVENT sockEvent_ = WSA_INVALID_EVENT;
    WSAEVENT stopEvent_ = WSA_INVALID_EVENT;
#else
    int wakeReadFd_ = -1;
    int wakeWriteFd_ = -1;
#endif
    std::atomic<bool> open_{false};
    std::atomic<bool> closing_{false};
    sockaddr_storage peerAddr_{};
    socklen_t peerAddrLen_ = 0;
    bool hasPeer_ = false;
    sockaddr_storage lastSender_{};
    socklen_t lastSenderLen_ = 0;
    bool hasLastSender_ = false;
    std::vector<uint8_t> dgramBuf_;
    size_t dgramOffset_ = 0;
    size_t dgramLen_ = 0;
};

} // namespace

std::unique_ptr<ITransport> createTcpClientTransport(const TcpClientConfig &cfg) {
    return std::make_unique<TcpClientTransport>(cfg);
}

std::unique_ptr<ITransport> createUdpTransport(const UdpConfig &cfg) {
    return std::make_unique<UdpTransport>(cfg);
}

std::unique_ptr<ITransport> createTransportFromConfig(const AppConfig &cfg) {
    switch (cfg.source) {
    case SourceKind::Demo: {
        DemoConfig dc;
        dc.channels = cfg.demoChannels;
        dc.sampleRateHz = cfg.demoSampleRateHz;
        dc.waveform = cfg.demoWaveform;
        dc.outputFormat = cfg.parser;
        dc.binaryType = cfg.binaryType;
        dc.binaryBigEndian = cfg.binaryBigEndian;
        dc.framedHeaderHex = cfg.framedHeaderHex;
        dc.framedLengthMode = cfg.framedLengthMode;
        dc.framedChecksum = cfg.framedChecksum;
        dc.framedChecksumIncludesLen = cfg.framedChecksumIncludesLen;
        dc.emitHeaderLine = cfg.asciiHeaderNames;
        return createDemoTransport(dc);
    }
    case SourceKind::Serial: {
        SerialConfig sc;
        sc.port = cfg.serialPort;
        sc.baudRate = cfg.baudRate;
        sc.dataBits = cfg.dataBits;
        sc.parity = cfg.parity;
        sc.stopBits = cfg.stopBits;
        sc.dtr = cfg.dtr;
        sc.rts = cfg.rts;
        return createSerialTransport(sc);
    }
    case SourceKind::TcpClient: {
        TcpClientConfig tc;
        tc.host = cfg.netHost;
        tc.port = cfg.netPort;
        tc.autoReconnect = cfg.autoReconnect;
        return createTcpClientTransport(tc);
    }
    case SourceKind::Udp: {
        UdpConfig uc;
        uc.listenPort = cfg.netPort;
        uc.peerHost = cfg.udpPeerHost;
        uc.peerPort = cfg.udpPeerPort;
        return createUdpTransport(uc);
    }
    }
    return createDemoTransport(DemoConfig{});
}

} // namespace lazplot
