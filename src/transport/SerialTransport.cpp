#include "transport/ITransport.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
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
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#ifdef __APPLE__
#include <IOKit/serial/ioss.h>
#endif
#endif

namespace lazplot {

#if defined(__linux__)
namespace detail {
bool setLinuxCustomBaudRate(int fd, uint32_t baudRate, int *errnoOut) noexcept;
} // namespace detail
#endif

namespace {

#ifdef _WIN32

std::string win32ErrorString(DWORD err) {
    char buf[256] = {};
    DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                             buf, static_cast<DWORD>(sizeof(buf) - 1), nullptr);
    while (n > 0 && (buf[n - 1] == '\r' || buf[n - 1] == '\n' || buf[n - 1] == ' ')) {
        buf[--n] = '\0';
    }
    return (n > 0) ? std::string(buf, n) : ("Win32 error " + std::to_string(err));
}

std::wstring utf8ToWide(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string wideToUtf8(const std::wstring &w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

int parseComNumber(const std::string &dev) noexcept {
    if (dev.size() <= 3) return -1;
    if (!((dev[0] == 'C' || dev[0] == 'c') && (dev[1] == 'O' || dev[1] == 'o') && (dev[2] == 'M' || dev[2] == 'm'))) {
        return -1;
    }
    int num = 0;
    for (size_t i = 3; i < dev.size(); ++i) {
        if (dev[i] < '0' || dev[i] > '9') return -1;
        num = num * 10 + (dev[i] - '0');
        if (num > 99999) return -1;
    }
    return num;
}

class SerialTransport final : public ITransport {
public:
    explicit SerialTransport(const SerialConfig &cfg) : cfg_(cfg) {}

    ~SerialTransport() override { close(); }

    bool open(std::string *errOut) override {
        std::lock_guard<std::mutex> ol(openMu_);
        close();
        if (cfg_.port.empty()) {
            if (errOut) *errOut = "Serial port name is empty";
            return false;
        }
        if (cfg_.baudRate == 0) {
            if (errOut) *errOut = "Serial baud rate must be > 0";
            return false;
        }

        // Always prefix \\.\ so COM10 and higher open reliably on Win32
        std::string devPath = cfg_.port;
        if (devPath.rfind("\\\\.\\", 0) != 0) {
            devPath = "\\\\.\\" + devPath;
        }

        std::wstring wpath = utf8ToWide(devPath);
        HANDLE h = CreateFileW(wpath.c_str(),
                               GENERIC_READ | GENERIC_WRITE,
                               0,
                               nullptr,
                               OPEN_EXISTING,
                               FILE_FLAG_OVERLAPPED,
                               nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD err = GetLastError();
            if (errOut) *errOut = "Open " + cfg_.port + " failed: " + win32ErrorString(err);
            return false;
        }

        // Expand RX/TX driver queues so 921600 bps bursts do not overflow the default 4 KB buffer
        SetupComm(h, 65536, 16384);
        PurgeComm(h, PURGE_RXABORT | PURGE_TXABORT | PURGE_RXCLEAR | PURGE_TXCLEAR);

        DCB dcb{};
        dcb.DCBlength = sizeof(DCB);
        if (!GetCommState(h, &dcb)) {
            DWORD err = GetLastError();
            CloseHandle(h);
            if (errOut) *errOut = "GetCommState failed: " + win32ErrorString(err);
            return false;
        }
        dcb.BaudRate = cfg_.baudRate;
        dcb.ByteSize = std::clamp<uint8_t>(cfg_.dataBits, 5, 8);
        dcb.Parity = (cfg_.parity == 1) ? ODDPARITY : ((cfg_.parity == 2) ? EVENPARITY : NOPARITY);
        dcb.fParity = (cfg_.parity != 0) ? TRUE : FALSE;
        dcb.StopBits = (cfg_.stopBits == 2) ? TWOSTOPBITS : ONESTOPBIT;
        dcb.fBinary = TRUE;
        dcb.fNull = FALSE;
        dcb.fErrorChar = FALSE;
        dcb.fTXContinueOnXoff = FALSE;
        dcb.fOutxCtsFlow = FALSE;
        dcb.fOutxDsrFlow = FALSE;
        dcb.fDsrSensitivity = FALSE;
        dcb.fOutX = FALSE;
        dcb.fInX = FALSE;
        dcb.fAbortOnError = FALSE;
        dcb.fDtrControl = cfg_.dtr ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
        dcb.fRtsControl = cfg_.rts ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;

        if (!SetCommState(h, &dcb)) {
            DWORD err = GetLastError();
            CloseHandle(h);
            if (errOut) *errOut = "SetCommState failed: " + win32ErrorString(err);
            return false;
        }

        // Return immediately if any byte is buffered or on first byte arrival; exact timeout
        // is enforced by WaitForMultipleObjects(rxEvent_, stopEvent_, timeoutMs).
        COMMTIMEOUTS to{};
        to.ReadIntervalTimeout = MAXDWORD;
        to.ReadTotalTimeoutMultiplier = MAXDWORD;
        to.ReadTotalTimeoutConstant = 60000;
        to.WriteTotalTimeoutMultiplier = 0;
        to.WriteTotalTimeoutConstant = 0;
        if (!SetCommTimeouts(h, &to)) {
            DWORD err = GetLastError();
            CloseHandle(h);
            if (errOut) *errOut = "SetCommTimeouts failed: " + win32ErrorString(err);
            return false;
        }

        HANDLE rxEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE txEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE stopEv = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!rxEv || !txEv || !stopEv) {
            if (rxEv) CloseHandle(rxEv);
            if (txEv) CloseHandle(txEv);
            if (stopEv) CloseHandle(stopEv);
            CloseHandle(h);
            if (errOut) *errOut = "Failed to create OVERLAPPED event objects";
            return false;
        }

        {
            std::lock_guard<std::mutex> rl(rxMu_);
            std::lock_guard<std::mutex> wl(txMu_);
            std::lock_guard<std::mutex> kl(wakeMu_);
            handle_ = h;
            rxEvent_ = rxEv;
            txEvent_ = txEv;
            stopEvent_ = stopEv;
            closing_.store(false, std::memory_order_release);
            open_.store(true, std::memory_order_release);
        }
        return true;
    }

    void close() override {
        // Phase 1: signal stopEvent_ & CancelIoEx under lightweight wakeMu_ (never held across IO)
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            closing_.store(true, std::memory_order_release);
            open_.store(false, std::memory_order_release);
            if (stopEvent_) {
                SetEvent(stopEvent_);
            }
            if (handle_ != INVALID_HANDLE_VALUE) {
                CancelIoEx(handle_, nullptr);
            }
        }

        // Phase 2: wait for in-flight read/write to leave, then safely close all kernel handles
        std::lock_guard<std::mutex> rl(rxMu_);
        std::lock_guard<std::mutex> wl(txMu_);
        std::lock_guard<std::mutex> kl(wakeMu_);
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
        if (rxEvent_) { CloseHandle(rxEvent_); rxEvent_ = nullptr; }
        if (txEvent_) { CloseHandle(txEvent_); txEvent_ = nullptr; }
        if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
    }

    bool isOpen() const noexcept override {
        return open_.load(std::memory_order_acquire);
    }

    int read(uint8_t *buf, size_t maxLen, int timeoutMs, std::string *errOut) override {
        if (!buf || maxLen == 0) return 0;
        std::lock_guard<std::mutex> rl(rxMu_);
        HANDLE h = INVALID_HANDLE_VALUE;
        HANDLE rxEv = nullptr;
        HANDLE stopEv = nullptr;
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (handle_ == INVALID_HANDLE_VALUE || closing_.load(std::memory_order_acquire)) return -1;
            h = handle_;
            rxEv = rxEvent_;
            stopEv = stopEvent_;
        }

        ResetEvent(rxEv);
        OVERLAPPED ov{};
        ov.hEvent = rxEv;

        DWORD toRead = static_cast<DWORD>(std::min<size_t>(maxLen, 65536));
        DWORD got = 0;
        if (ReadFile(h, buf, toRead, &got, &ov)) {
            return static_cast<int>(got);
        }
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
            if (err == ERROR_OPERATION_ABORTED && closing_.load(std::memory_order_acquire)) return -1;
            if (errOut) *errOut = "Serial read error: " + win32ErrorString(err);
            return -1;
        }

        HANDLE waits[2] = {rxEv, stopEv};
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, static_cast<DWORD>(std::max(1, timeoutMs)));
        DWORD waitErr = (w == WAIT_FAILED) ? GetLastError() : ERROR_SUCCESS;
        if (w == WAIT_OBJECT_0) {
            if (GetOverlappedResult(h, &ov, &got, FALSE)) {
                return static_cast<int>(got);
            }
            DWORD ge = GetLastError();
            if (ge == ERROR_OPERATION_ABORTED && closing_.load(std::memory_order_acquire)) return -1;
            if (errOut) *errOut = "Serial overlapped read error: " + win32ErrorString(ge);
            return -1;
        }

        // Timeout, stopEvent, or WAIT_FAILED: cancel this specific OVERLAPPED IO and wait for completion
        CancelIoEx(h, &ov);
        DWORD drained = 0;
        BOOL ok = GetOverlappedResult(h, &ov, &drained, TRUE);
        DWORD ge = ok ? ERROR_SUCCESS : GetLastError();
        if (closing_.load(std::memory_order_acquire) || w == WAIT_OBJECT_0 + 1) {
            return -1;
        }
        if (w == WAIT_FAILED) {
            if (errOut) *errOut = "Serial wait failed: " + win32ErrorString(waitErr);
            return -1;
        }
        if (!ok && ge != ERROR_OPERATION_ABORTED) {
            if (errOut) *errOut = "Serial device error: " + win32ErrorString(ge);
            return -1;
        }
        return static_cast<int>(drained);
    }

    int write(const uint8_t *data, size_t len, std::string *errOut) override {
        if (!data || len == 0) return 0;
        std::lock_guard<std::mutex> wl(txMu_);
        HANDLE h = INVALID_HANDLE_VALUE;
        HANDLE txEv = nullptr;
        HANDLE stopEv = nullptr;
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (handle_ == INVALID_HANDLE_VALUE || closing_.load(std::memory_order_acquire)) {
                if (errOut) *errOut = "Serial port is closed";
                return -1;
            }
            h = handle_;
            txEv = txEvent_;
            stopEv = stopEvent_;
        }

        ResetEvent(txEv);
        OVERLAPPED ov{};
        ov.hEvent = txEv;
        DWORD toWrite = static_cast<DWORD>(std::min<size_t>(len, 4096));
        DWORD written = 0;
        if (WriteFile(h, data, toWrite, &written, &ov)) {
            return static_cast<int>(written);
        }
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
            if (errOut) *errOut = "Serial write error: " + win32ErrorString(err);
            return -1;
        }

        // Allow generous timeout for low baud rates while still aborting instantaneously on stopEv
        HANDLE waits[2] = {txEv, stopEv};
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, 5000);
        if (w == WAIT_OBJECT_0) {
            if (GetOverlappedResult(h, &ov, &written, FALSE)) {
                return (written > 0) ? static_cast<int>(written) : -1;
            }
            DWORD ge = GetLastError();
            if (errOut) *errOut = "Serial overlapped write error: " + win32ErrorString(ge);
            return -1;
        }

        CancelIoEx(h, &ov);
        DWORD completed = 0;
        GetOverlappedResult(h, &ov, &completed, TRUE);
        if (closing_.load(std::memory_order_acquire) || w == WAIT_OBJECT_0 + 1) {
            if (errOut) *errOut = "Serial port closed";
            return -1;
        }
        if (completed > 0) return static_cast<int>(completed);
        if (errOut) *errOut = "Serial write timeout";
        return -1;
    }

    std::string description() const override {
        return "Serial (" + cfg_.port + " @ " + std::to_string(cfg_.baudRate) + ")";
    }

private:
    SerialConfig cfg_;
    std::mutex openMu_;
    std::mutex rxMu_;
    std::mutex txMu_;
    std::mutex wakeMu_;
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    HANDLE rxEvent_ = nullptr;
    HANDLE txEvent_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    std::atomic<bool> open_{false};
    std::atomic<bool> closing_{false};
};

#else // POSIX (Linux + macOS)

void setCloExec(int fd) noexcept {
    if (fd >= 0) {
        int flags = fcntl(fd, F_GETFD);
        if (flags >= 0) fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
}

speed_t toStandardBaud(uint32_t baud, bool &matched) noexcept {
    matched = true;
    switch (baud) {
    case 1200: return B1200;
    case 2400: return B2400;
    case 4800: return B4800;
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
    case 230400: return B230400;
#ifdef B460800
    case 460800: return B460800;
#endif
#ifdef B500000
    case 500000: return B500000;
#endif
#ifdef B921600
    case 921600: return B921600;
#endif
#ifdef B1000000
    case 1000000: return B1000000;
#endif
    default:
        matched = false;
        return B115200;
    }
}

class SerialTransport final : public ITransport {
public:
    explicit SerialTransport(const SerialConfig &cfg) : cfg_(cfg) {}

    ~SerialTransport() override { close(); }

    bool open(std::string *errOut) override {
        std::lock_guard<std::mutex> ol(openMu_);
        close();
        if (cfg_.port.empty()) {
            if (errOut) *errOut = "Serial device path is empty";
            return false;
        }
        if (cfg_.baudRate == 0) {
            if (errOut) *errOut = "Serial baud rate must be > 0";
            return false;
        }

        // O_NONBLOCK prevents blocking in open() when DCD carrier line is absent; O_CLOEXEC avoids child inheritance
        int openFlags = O_RDWR | O_NOCTTY | O_NONBLOCK;
#ifdef O_CLOEXEC
        openFlags |= O_CLOEXEC;
#endif
        int fd = ::open(cfg_.port.c_str(), openFlags);
        if (fd < 0) {
            if (errOut) *errOut = "Open " + cfg_.port + " failed: " + std::strerror(errno);
            return false;
        }
        setCloExec(fd);

        struct termios tio{};
        if (tcgetattr(fd, &tio) != 0) {
            int e = errno;
            ::close(fd);
            if (errOut) *errOut = std::string("tcgetattr failed: ") + std::strerror(e);
            return false;
        }

        cfmakeraw(&tio);
        tio.c_cflag |= static_cast<tcflag_t>(CLOCAL | CREAD);
        tio.c_cflag &= ~static_cast<tcflag_t>(CSIZE);
        switch (cfg_.dataBits) {
        case 5: tio.c_cflag |= CS5; break;
        case 6: tio.c_cflag |= CS6; break;
        case 7: tio.c_cflag |= CS7; break;
        default: tio.c_cflag |= CS8; break;
        }

        tio.c_cflag &= ~static_cast<tcflag_t>(PARENB | PARODD);
        if (cfg_.parity == 1) tio.c_cflag |= static_cast<tcflag_t>(PARENB | PARODD);
        else if (cfg_.parity == 2) tio.c_cflag |= static_cast<tcflag_t>(PARENB);

        if (cfg_.stopBits == 2) tio.c_cflag |= CSTOPB;
        else tio.c_cflag &= ~static_cast<tcflag_t>(CSTOPB);

#ifdef CRTSCTS
        tio.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
#endif
        tio.c_cc[VMIN] = 0;
        tio.c_cc[VTIME] = 0;

        bool stdBaud = false;
        speed_t spd = toStandardBaud(cfg_.baudRate, stdBaud);
        // Always set a valid baseline speed before tcsetattr (even when custom baud follows)
        cfsetispeed(&tio, spd);
        cfsetospeed(&tio, spd);

        if (tcsetattr(fd, TCSANOW, &tio) != 0) {
            int e = errno;
            ::close(fd);
            if (errOut) *errOut = std::string("tcsetattr failed: ") + std::strerror(e);
            return false;
        }

        // Custom / high baud rates after tcsetattr()
        if (!stdBaud) {
#if defined(__linux__)
            int e = 0;
            if (!detail::setLinuxCustomBaudRate(fd, cfg_.baudRate, &e)) {
                ::close(fd);
                if (errOut) *errOut = std::string("Linux termios2 custom baud failed: ") + std::strerror(e);
                return false;
            }
#elif defined(__APPLE__)
            speed_t customSpd = static_cast<speed_t>(cfg_.baudRate);
            if (ioctl(fd, IOSSIOSPEED, &customSpd) != 0) {
                int e = errno;
                ::close(fd);
                if (errOut) *errOut = std::string("macOS IOSSIOSPEED failed: ") + std::strerror(e);
                return false;
            }
#else
            ::close(fd);
            if (errOut) *errOut = "Unsupported custom baud rate on this OS";
            return false;
#endif
        }

        // Apply DTR / RTS modem control lines (best effort; PTYs may not support TIOCMGET)
        int mctl = 0;
        if (ioctl(fd, TIOCMGET, &mctl) == 0) {
            if (cfg_.dtr) mctl |= TIOCM_DTR; else mctl &= ~TIOCM_DTR;
            if (cfg_.rts) mctl |= TIOCM_RTS; else mctl &= ~TIOCM_RTS;
            ioctl(fd, TIOCMSET, &mctl);
        }

        tcflush(fd, TCIOFLUSH);

        int wakePipe[2] = {-1, -1};
        if (pipe(wakePipe) == 0) {
            setCloExec(wakePipe[0]);
            setCloExec(wakePipe[1]);
            fcntl(wakePipe[0], F_SETFL, O_NONBLOCK);
            fcntl(wakePipe[1], F_SETFL, O_NONBLOCK);
        }

        {
            std::lock_guard<std::mutex> rl(rxMu_);
            std::lock_guard<std::mutex> wl(txMu_);
            std::lock_guard<std::mutex> kl(wakeMu_);
            fd_ = fd;
            wakeReadFd_ = wakePipe[0];
            wakeWriteFd_ = wakePipe[1];
            closing_.store(false, std::memory_order_release);
            open_.store(true, std::memory_order_release);
        }
        return true;
    }

    void close() override {
        // Phase 1: signal self-pipe under wakeMu_ (guarantees wakeWriteFd_ cannot be closed concurrently)
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            closing_.store(true, std::memory_order_release);
            open_.store(false, std::memory_order_release);
            if (wakeWriteFd_ >= 0) {
                uint8_t b = 1;
                ssize_t ignored = ::write(wakeWriteFd_, &b, 1);
                (void)ignored;
            }
        }

        // Phase 2: join any in-flight read/write, then close all FDs safely
        std::lock_guard<std::mutex> rl(rxMu_);
        std::lock_guard<std::mutex> wl(txMu_);
        std::lock_guard<std::mutex> kl(wakeMu_);
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
        if (wakeReadFd_ >= 0) { ::close(wakeReadFd_); wakeReadFd_ = -1; }
        if (wakeWriteFd_ >= 0) { ::close(wakeWriteFd_); wakeWriteFd_ = -1; }
    }

    bool isOpen() const noexcept override {
        return open_.load(std::memory_order_acquire);
    }

    int read(uint8_t *buf, size_t maxLen, int timeoutMs, std::string *errOut) override {
        if (!buf || maxLen == 0) return 0;
        std::lock_guard<std::mutex> rl(rxMu_);
        int fd = -1;
        int wakeFd = -1;
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (fd_ < 0 || closing_.load(std::memory_order_acquire)) return -1;
            fd = fd_;
            wakeFd = wakeReadFd_;
        }

        struct pollfd pfds[2]{};
        pfds[0].fd = fd;
        pfds[0].events = POLLIN;
        nfds_t nfds = 1;
        if (wakeFd >= 0) {
            pfds[1].fd = wakeFd;
            pfds[1].events = POLLIN;
            nfds = 2;
        }

        int rc = ::poll(pfds, nfds, std::max(1, timeoutMs));
        if (rc < 0) {
            if (errno == EINTR) return 0;
            if (errOut) *errOut = std::string("Serial poll error: ") + std::strerror(errno);
            return -1;
        }
        if (rc == 0) return 0; // timeout
        if (nfds == 2 && (pfds[1].revents & POLLIN)) return -1; // close() wakeup
        if (pfds[0].revents & (POLLERR | POLLNVAL)) {
            if (errOut) *errOut = "Serial device error";
            return -1;
        }

        // Drain POLLIN BEFORE checking POLLHUP so tail bytes are never lost
        if (pfds[0].revents & POLLIN) {
            while (true) {
                ssize_t n = ::read(fd, buf, maxLen);
                if (n > 0) return static_cast<int>(n);
                if (n == 0) {
                    if (errOut) *errOut = "Serial device disconnected (EOF)";
                    return -1;
                }
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                if (errOut) *errOut = std::string("Serial read error: ") + std::strerror(errno);
                return -1;
            }
        }
        if (pfds[0].revents & POLLHUP) {
            if (errOut) *errOut = "Serial device disconnected";
            return -1;
        }
        return 0;
    }

    int write(const uint8_t *data, size_t len, std::string *errOut) override {
        if (!data || len == 0) return 0;
        std::lock_guard<std::mutex> wl(txMu_);
        int fd = -1;
        int wakeFd = -1;
        {
            std::lock_guard<std::mutex> kl(wakeMu_);
            if (fd_ < 0 || closing_.load(std::memory_order_acquire)) {
                if (errOut) *errOut = "Serial device is closed";
                return -1;
            }
            fd = fd_;
            wakeFd = wakeReadFd_;
        }

        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);
        while (!closing_.load(std::memory_order_acquire)) {
            ssize_t w = ::write(fd, data, len);
            if (w > 0) return static_cast<int>(w);
            if (w < 0) {
                if (errno == EINTR) continue;
                if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    if (errOut) *errOut = std::string("Serial write error: ") + std::strerror(errno);
                    return -1;
                }
            }

            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                if (errOut) *errOut = "Serial write timeout";
                return -1;
            }
            int remMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            struct pollfd pfds[2]{};
            pfds[0].fd = fd;
            pfds[0].events = POLLOUT;
            nfds_t nfds = 1;
            if (wakeFd >= 0) {
                pfds[1].fd = wakeFd;
                pfds[1].events = POLLIN;
                nfds = 2;
            }
            int rc = ::poll(pfds, nfds, std::clamp(remMs, 1, 200));
            if (rc < 0) {
                if (errno == EINTR) continue;
                if (errOut) *errOut = std::string("Serial write poll error: ") + std::strerror(errno);
                return -1;
            }
            if (nfds == 2 && (pfds[1].revents & POLLIN)) {
                if (errOut) *errOut = "Serial device closed";
                return -1;
            }
            if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                if (errOut) *errOut = "Serial device disconnected";
                return -1;
            }
        }
        if (errOut) *errOut = "Serial device closed";
        return -1;
    }

    std::string description() const override {
        return "Serial (" + cfg_.port + " @ " + std::to_string(cfg_.baudRate) + ")";
    }

private:
    SerialConfig cfg_;
    std::mutex openMu_;
    std::mutex rxMu_;
    std::mutex txMu_;
    std::mutex wakeMu_;
    int fd_ = -1;
    int wakeReadFd_ = -1;
    int wakeWriteFd_ = -1;
    std::atomic<bool> open_{false};
    std::atomic<bool> closing_{false};
};

#endif

} // namespace

std::vector<SerialPortInfo> enumerateSerialPorts() {
    std::vector<SerialPortInfo> out;
#ifdef _WIN32
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ, &key) == ERROR_SUCCESS) {
        DWORD idx = 0;
        wchar_t valName[256];
        wchar_t valData[256];
        while (true) {
            DWORD nameLen = 256;
            DWORD dataBytes = sizeof(valData);
            DWORD type = 0;
            LONG rc = RegEnumValueW(key, idx++, valName, &nameLen, nullptr, &type,
                                    reinterpret_cast<LPBYTE>(valData), &dataBytes);
            if (rc == ERROR_NO_MORE_ITEMS) break;
            if (rc != ERROR_SUCCESS && rc != ERROR_MORE_DATA) break;
            if (rc == ERROR_SUCCESS && type == REG_SZ && dataBytes >= sizeof(wchar_t)) {
                size_t wchars = dataBytes / sizeof(wchar_t);
                while (wchars > 0 && valData[wchars - 1] == L'\0') --wchars;
                std::string com = wideToUtf8(std::wstring(valData, wchars));
                std::string dev = wideToUtf8(std::wstring(valName, nameLen));
                if (!com.empty()) {
                    out.push_back({com, com + " (" + dev + ")"});
                }
            }
        }
        RegCloseKey(key);
    }
    std::sort(out.begin(), out.end(), [](const SerialPortInfo &a, const SerialPortInfo &b) {
        int na = parseComNumber(a.device);
        int nb = parseComNumber(b.device);
        if (na >= 0 && nb >= 0 && na != nb) return na < nb;
        return a.device < b.device;
    });
#else
    DIR *dir = opendir("/dev");
    if (dir) {
        struct dirent *ent = nullptr;
        while ((ent = readdir(dir)) != nullptr) {
            std::string nm(ent->d_name);
#ifdef __APPLE__
            bool match = (nm.rfind("cu.", 0) == 0);
#else
            bool match = (nm.rfind("ttyUSB", 0) == 0 ||
                          nm.rfind("ttyACM", 0) == 0 ||
                          nm.rfind("ttyAMA", 0) == 0 ||
                          nm.rfind("ttyS", 0) == 0);
#endif
            if (match) {
                std::string full = "/dev/" + nm;
                out.push_back({full, full});
            }
        }
        closedir(dir);
    }
    std::sort(out.begin(), out.end(), [](const SerialPortInfo &a, const SerialPortInfo &b) {
        return a.device < b.device;
    });
#endif
    return out;
}

std::unique_ptr<ITransport> createSerialTransport(const SerialConfig &cfg) {
    return std::make_unique<SerialTransport>(cfg);
}

} // namespace lazplot
