#if defined(__linux__)

#include <asm/termbits.h>
#include <cerrno>
#include <cstdint>
#include <sys/ioctl.h>

namespace lazplot {
namespace detail {

// Isolated translation unit for Linux termios2 (BOTHER) so <asm/termbits.h>
// never collides with <termios.h> struct definitions in SerialTransport.cpp.
bool setLinuxCustomBaudRate(int fd, uint32_t baudRate, int *errnoOut) noexcept {
    struct termios2 tio{};
    if (ioctl(fd, TCGETS2, &tio) != 0) {
        if (errnoOut) *errnoOut = errno;
        return false;
    }
    tio.c_cflag &= ~static_cast<tcflag_t>(CBAUD);
#ifdef CIBAUD
    tio.c_cflag &= ~static_cast<tcflag_t>(CIBAUD);
#elif defined(IBSHIFT)
    tio.c_cflag &= ~static_cast<tcflag_t>(CBAUD << IBSHIFT);
#endif
    tio.c_cflag |= static_cast<tcflag_t>(BOTHER);
    tio.c_ispeed = baudRate;
    tio.c_ospeed = baudRate;
    if (ioctl(fd, TCSETS2, &tio) != 0) {
        if (errnoOut) *errnoOut = errno;
        return false;
    }
    return true;
}

} // namespace detail
} // namespace lazplot

#else

namespace lazplot {
namespace detail {
void serialBaudLinuxPlaceholder() noexcept {}
} // namespace detail
} // namespace lazplot

#endif
