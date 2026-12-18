#include "core/Engine.hpp"
#include "transport/ITransport.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using TestSock = SOCKET;
constexpr TestSock kBadSock = INVALID_SOCKET;
static void closeTestSock(TestSock s) { if (s != kBadSock) closesocket(s); }
static void setRecvTimeoutMs(TestSock s, int ms) {
    DWORD tv = static_cast<DWORD>(ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof(tv));
}
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using TestSock = int;
constexpr TestSock kBadSock = -1;
static void closeTestSock(TestSock s) { if (s != kBadSock) ::close(s); }
static void setRecvTimeoutMs(TestSock s, int ms) {
    struct timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}
#endif

using namespace lazplot;

namespace {

int gFailures = 0;

void check(bool cond, const char *expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL [test_transport.cpp:%d]: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void setNoSigPipe(TestSock s) {
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
    (void)s;
#endif
}

void testSerialEnumerationAndInvalidOpen() {
    auto ports = enumerateSerialPorts();
    for (const auto &p : ports) {
        CHECK(!p.device.empty());
        CHECK(!p.displayName.empty());
    }

    SerialConfig badCfg;
#ifdef _WIN32
    badCfg.port = "COM254";
#else
    badCfg.port = "/dev/lazplot_nonexistent_tty99";
#endif
    auto st = createSerialTransport(badCfg);
    std::string err;
    CHECK(!st->open(&err));
    CHECK(!err.empty());
    CHECK(!st->isOpen());
    // Double close must be safe
    st->close();
    st->close();
}

void testTcpLoopbackDisconnectAndAutoReconnect() {
#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    TestSock srv = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(srv != kBadSock);
    int reuse = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));
    setRecvTimeoutMs(srv, 3000);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(::bind(srv, reinterpret_cast<const sockaddr *>(&addr), sizeof(addr)) == 0);
    CHECK(::listen(srv, 4) == 0);

    sockaddr_in bound{};
    socklen_t blen = sizeof(bound);
    CHECK(getsockname(srv, reinterpret_cast<sockaddr *>(&bound), &blen) == 0);
    uint16_t port = ntohs(bound.sin_port);
    CHECK(port > 0);

    std::atomic<bool> serverGotTx{false};
    std::atomic<bool> dropFirstClient{false};
    std::atomic<bool> stopServer{false};
    std::atomic<int> acceptedClients{0};

    std::thread serverThread([&]() {
        // Session 1: send 100 frames, verify client TX, then close socket when signaled (tests disconnect & auto-reconnect)
        TestSock cli1 = ::accept(srv, nullptr, nullptr);
        if (cli1 != kBadSock) {
            acceptedClients.fetch_add(1);
            setNoSigPipe(cli1);
            setRecvTimeoutMs(cli1, 2000);

            for (int i = 0; i < 100 && !stopServer.load(); ++i) {
                std::string line = std::to_string(i * 0.5) + "," + std::to_string(-i * 0.25) + "\r\n";
                int flags = 0;
#ifdef MSG_NOSIGNAL
                flags |= MSG_NOSIGNAL;
#endif
                ::send(cli1, line.data(), static_cast<int>(line.size()), flags);
            }

            // Loop recv until "HELLO" arrives (handles TCP stream fragmentation)
            std::string rxAcc;
            char rxBuf[64];
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            while (!stopServer.load() && std::chrono::steady_clock::now() < deadline) {
                int n = static_cast<int>(::recv(cli1, rxBuf, sizeof(rxBuf), 0));
                if (n <= 0) break;
                rxAcc.append(rxBuf, static_cast<size_t>(n));
                if (rxAcc.find("HELLO") != std::string::npos) {
                    serverGotTx.store(true);
                    break;
                }
            }

            while (!dropFirstClient.load() && !stopServer.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            closeTestSock(cli1);
        }

        // Session 2: accept auto-reconnected client and send 50 more frames
        if (!stopServer.load()) {
            TestSock cli2 = ::accept(srv, nullptr, nullptr);
            if (cli2 != kBadSock) {
                acceptedClients.fetch_add(1);
                setNoSigPipe(cli2);
                for (int i = 0; i < 50 && !stopServer.load(); ++i) {
                    std::string line = "10.0,20.0\r\n";
                    int flags = 0;
#ifdef MSG_NOSIGNAL
                    flags |= MSG_NOSIGNAL;
#endif
                    ::send(cli2, line.data(), static_cast<int>(line.size()), flags);
                }
                while (!stopServer.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                closeTestSock(cli2);
            }
        }
    });

    Engine engine(4096, 1024 * 1024, 10000);
    std::atomic<int> disconnectEvents{0};
    std::atomic<int> reconnectEvents{0};
    engine.setStatusCallback([&](bool conn, const std::string &msg) {
        if (!conn && msg.find("Reconnecting") != std::string::npos) disconnectEvents.fetch_add(1);
        if (conn && msg.find("Reconnected") != std::string::npos) reconnectEvents.fetch_add(1);
    });

    AppConfig cfg;
    cfg.source = SourceKind::TcpClient;
    cfg.netHost = "127.0.0.1";
    cfg.netPort = port;
    cfg.autoReconnect = true;
    cfg.parser = ParserKind::Ascii;

    std::string err;
    bool started = engine.startFromConfig(cfg, &err);
    CHECK(started);
    if (started) {
        for (int i = 0; i < 200 && engine.channels().size() < 100; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(engine.channels().size() == 100);
        CHECK(engine.channels().activeChannels() == 2);

        CommandSlot txCmd{"Hello", "HELLO", false, LineEndingKind::CRLF};
        CHECK(engine.sendCommand(txCmd, &err));
        for (int i = 0; i < 150 && !serverGotTx.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(serverGotTx.load());

        // Trigger server-side drop -> verify autoReconnect recovers and receives +50 frames!
        dropFirstClient.store(true);
        for (int i = 0; i < 300 && engine.channels().size() < 150; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(acceptedClients.load() == 2);
        CHECK(disconnectEvents.load() >= 1);
        CHECK(reconnectEvents.load() >= 1);
        CHECK(engine.channels().size() == 150);

        // Verify fast stop wakeup (allow 200 ms headroom for shared CI VMs)
        auto t0 = std::chrono::steady_clock::now();
        engine.stop();
        auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(stopMs < 200);
        // Double stop must be safe
        engine.stop();
    }

    stopServer.store(true);
#ifndef _WIN32
    ::shutdown(srv, SHUT_RDWR);
#endif
    closeTestSock(srv); // close listening socket BEFORE join() so accept() can never hang
    serverThread.join();

    // Refused loopback connect MUST fail fast (far below 8000 ms connectTimeoutMs)
    TcpClientConfig refused;
    refused.host = "127.0.0.1";
    refused.port = port;
    refused.connectTimeoutMs = 8000;
    auto badTcp = createTcpClientTransport(refused);
    auto t1 = std::chrono::steady_clock::now();
    CHECK(!badTcp->open(&err));
    auto failMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
    // On Windows WSAEventSelect fails fast (~1-2.2s on Win loopback retry); on Linux instant (<50ms); never hits 8000ms hang
    CHECK(failMs < 5000);

#ifdef _WIN32
    WSACleanup();
#endif
}

void testUdpLargeDatagramAndFallbackPeer() {
#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    TestSock peer = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    CHECK(peer != kBadSock);
    setRecvTimeoutMs(peer, 1500);

    sockaddr_in peerAddr{};
    peerAddr.sin_family = AF_INET;
    peerAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    peerAddr.sin_port = 0;
    CHECK(::bind(peer, reinterpret_cast<const sockaddr *>(&peerAddr), sizeof(peerAddr)) == 0);

    // Ephemeral listen port = 0 directly on UdpTransport (no TOCTOU port probe!)
    UdpConfig uc;
    uc.listenPort = 0;
    uc.bindAddress = "127.0.0.1";
    // Leave peerHost empty to exercise lastSender_ fallback reply!
    auto udp = createUdpTransport(uc);
    std::string err;
    CHECK(udp->open(&err));

    // Parse actual bound port from description "UDP (:12345)"
    std::string desc = udp->description();
    uint16_t listenPort = 0;
    size_t colon = desc.find(':');
    if (colon != std::string::npos) {
        listenPort = static_cast<uint16_t>(std::atoi(desc.c_str() + colon + 1));
    }
    CHECK(listenPort > 0);

    // Write before any packet arrives must fail with clear error
    const uint8_t ping[] = {'P', 'I', 'N', 'G'};
    CHECK(udp->write(ping, sizeof(ping), &err) < 0);

    // Exercise multi-slice dgramBuf_ drain portably across all OSes (7,500 B fits under macOS 9,216 B maxdgram,
    // read in 1,024-byte slices!)
    std::string sliceDgram;
    sliceDgram.reserve(8000);
    for (int i = 0; i < 500; ++i) {
        sliceDgram += "1.25,2.50,3.75\n"; // 15 bytes x 500 = 7,500 bytes
    }
    CHECK(sliceDgram.size() == 7500);

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    dst.sin_port = htons(listenPort);

    int sentSlice = static_cast<int>(::sendto(peer, sliceDgram.data(), static_cast<int>(sliceDgram.size()), 0,
                                              reinterpret_cast<const sockaddr *>(&dst), sizeof(dst)));
    CHECK(sentSlice == static_cast<int>(sliceDgram.size()));

    std::string drained;
    drained.reserve(7500);
    uint8_t smallBuf[1024];
    for (int tries = 0; tries < 32 && drained.size() < sliceDgram.size(); ++tries) {
        int r = udp->read(smallBuf, sizeof(smallBuf), 500, &err);
        CHECK(r > 0);
        drained.append(reinterpret_cast<const char *>(smallBuf), static_cast<size_t>(r));
    }
    CHECK(drained == sliceDgram);

    // Read 2,000 frames via Engine + exercise lastSender_ fallback reply (bind ephemeral port 0 directly, zero TOCTOU)
    udp->close();
    Engine engine(4096, 2 * 1024 * 1024, 10000);
    uc.listenPort = 0;
    CHECK(engine.start(createUdpTransport(uc), createAsciiParser(false), &err));
    std::string engDesc = engine.transportDescription();
    uint16_t engPort = 0;
    size_t engColon = engDesc.find(':');
    if (engColon != std::string::npos) {
        engPort = static_cast<uint16_t>(std::atoi(engDesc.c_str() + engColon + 1));
    }
    CHECK(engPort > 0);
    dst.sin_port = htons(engPort);

#ifdef __APPLE__
    // macOS kernel defaults net.inet.udp.maxdgram = 9216, so send 4 x 7,500 B datagrams
    for (int chunk = 0; chunk < 4; ++chunk) {
        int sent = static_cast<int>(::sendto(peer, sliceDgram.data(), static_cast<int>(sliceDgram.size()), 0,
                                             reinterpret_cast<const sockaddr *>(&dst), sizeof(dst)));
        CHECK(sent == static_cast<int>(sliceDgram.size()));
    }
#else
    // On Windows/Linux, send a single 30 KB datagram (> Engine's 16 KB readBuf) to exercise Engine multi-slice drain
    std::string bigDgram;
    bigDgram.reserve(30000);
    for (int chunk = 0; chunk < 4; ++chunk) bigDgram += sliceDgram;
    CHECK(bigDgram.size() == 30000);
    int sent = static_cast<int>(::sendto(peer, bigDgram.data(), static_cast<int>(bigDgram.size()), 0,
                                         reinterpret_cast<const sockaddr *>(&dst), sizeof(dst)));
    CHECK(sent == static_cast<int>(bigDgram.size()));
#endif

    for (int i = 0; i < 200 && engine.channels().size() < 2000; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(engine.channels().size() == 2000);
    CHECK(engine.channels().activeChannels() == 3);

    // Reply without explicit peerHost -> must route to lastSender_!
    CommandSlot cmd{"UdpReply", "UDP_OK", false, LineEndingKind::None};
    CHECK(engine.sendCommand(cmd, &err));

    char rxBuf[64] = {};
    int got = static_cast<int>(::recv(peer, rxBuf, sizeof(rxBuf) - 1, 0));
    CHECK(got == 6 && std::memcmp(rxBuf, "UDP_OK", 6) == 0);

    auto t0 = std::chrono::steady_clock::now();
    engine.stop();
    auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(stopMs < 200);

    // Invalid peerHost must fail open() loudly
    UdpConfig badPeer;
    badPeer.listenPort = 0;
    badPeer.peerHost = "nonexistent.invalid.lazplot.local";
    badPeer.peerPort = 9000;
    auto badUdp = createUdpTransport(badPeer);
    CHECK(!badUdp->open(&err));

    closeTestSock(peer);
#ifdef _WIN32
    WSACleanup();
#endif
}

#if !defined(_WIN32)
void testPosixPtySerialLoopback() {
    int masterFd = posix_openpt(O_RDWR | O_NOCTTY);
    if (masterFd < 0) return; // skip if PTY unavailable in container
    if (grantpt(masterFd) != 0 || unlockpt(masterFd) != 0) {
        ::close(masterFd);
        return;
    }
    const char *slaveName = ptsname(masterFd);
    if (!slaveName) {
        ::close(masterFd);
        return;
    }

    SerialConfig sc;
    sc.port = slaveName;
    sc.baudRate = 115200;
    auto st = createSerialTransport(sc);
    std::string err;
    if (!st->open(&err)) {
        CHECK(false);
        ::close(masterFd);
        return;
    }
    CHECK(st->isOpen());

    // Write from master -> read via SerialTransport (loop until full message arrives)
    const char *msg = "3.14,2.71\r\n";
    const size_t msgLen = std::strlen(msg);
    ssize_t mw = ::write(masterFd, msg, msgLen);
    CHECK(mw == static_cast<ssize_t>(msgLen));

    std::string rxAcc;
    uint8_t rxBuf[64] = {};
    auto rxDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (rxAcc.size() < msgLen && std::chrono::steady_clock::now() < rxDeadline) {
        int got = st->read(rxBuf, sizeof(rxBuf), 200, &err);
        if (got < 0) break;
        if (got > 0) rxAcc.append(reinterpret_cast<const char *>(rxBuf), static_cast<size_t>(got));
    }
    CHECK(rxAcc == msg);

    // Write from SerialTransport -> read from master with poll() timeout (never hangs)
    const char *tx = "CMD_OK";
    const size_t txLen = std::strlen(tx);
    int sw = st->write(reinterpret_cast<const uint8_t *>(tx), txLen, &err);
    CHECK(sw == static_cast<int>(txLen));

    std::string mAcc;
    char mRx[64] = {};
    auto mDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
    while (mAcc.size() < txLen && std::chrono::steady_clock::now() < mDeadline) {
        struct pollfd pfd{};
        pfd.fd = masterFd;
        pfd.events = POLLIN;
        int prc = ::poll(&pfd, 1, 200);
        if (prc <= 0) continue;
        ssize_t mr = ::read(masterFd, mRx, sizeof(mRx));
        if (mr <= 0) break;
        mAcc.append(mRx, static_cast<size_t>(mr));
    }
    CHECK(mAcc == tx);

    // Closing master PTY must make SerialTransport::read() return -1 (disconnect, NOT busy-spin 0)
    ::close(masterFd);
    int eofRc = st->read(rxBuf, sizeof(rxBuf), 200, &err);
    CHECK(eofRc < 0);

    // Fast close + concurrent double close
    auto t0 = std::chrono::steady_clock::now();
    st->close();
    st->close();
    auto closeMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(closeMs < 200);
}
#endif

} // namespace

int main() {
    testSerialEnumerationAndInvalidOpen();
    testTcpLoopbackDisconnectAndAutoReconnect();
    testUdpLargeDatagramAndFallbackPeer();
#if !defined(_WIN32)
    testPosixPtySerialLoopback();
#endif

    if (gFailures == 0) {
        std::printf("PASS: test_transport (all checks passed)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_transport (%d failures)\n", gFailures);
    return 1;
}
