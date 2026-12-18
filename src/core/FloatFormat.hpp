#pragma once

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#if defined(_WIN32)
#include <locale.h>
#elif defined(__APPLE__)
#include <xlocale.h>
#else
#include <locale.h>
#endif

// Detect floating-point std::from_chars / std::to_chars availability separately.
// libc++ < 20 defined __cpp_lib_to_chars before floating-point from_chars was implemented.
#if defined(_MSC_VER)
#define LAZPLOT_HAS_FLOAT_FROM_CHARS 1
#define LAZPLOT_HAS_FLOAT_TO_CHARS 1
#elif defined(__APPLE__)
#define LAZPLOT_HAS_FLOAT_FROM_CHARS 0
#define LAZPLOT_HAS_FLOAT_TO_CHARS 0
#elif defined(_LIBCPP_VERSION)
#if _LIBCPP_VERSION >= 200000
#define LAZPLOT_HAS_FLOAT_FROM_CHARS 1
#else
#define LAZPLOT_HAS_FLOAT_FROM_CHARS 0
#endif
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
#define LAZPLOT_HAS_FLOAT_TO_CHARS 1
#else
#define LAZPLOT_HAS_FLOAT_TO_CHARS 0
#endif
#elif defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
#define LAZPLOT_HAS_FLOAT_FROM_CHARS 1
#define LAZPLOT_HAS_FLOAT_TO_CHARS 1
#else
#define LAZPLOT_HAS_FLOAT_FROM_CHARS 0
#define LAZPLOT_HAS_FLOAT_TO_CHARS 0
#endif

namespace lazplot {

// C-Locale independent floating-point parsing & formatting.
// LCL / GTK / Qt initialization may mutate process LC_NUMERIC (e.g., decimal comma
// in European locales), so raw strtod/snprintf must never be called directly.
namespace floatfmt {

#if !LAZPLOT_HAS_FLOAT_FROM_CHARS || !LAZPLOT_HAS_FLOAT_TO_CHARS
#if defined(_WIN32)
inline _locale_t cLocale() noexcept {
    static _locale_t loc = _create_locale(LC_NUMERIC, "C");
    return loc;
}
#else
inline locale_t cLocale() noexcept {
    static locale_t loc = newlocale(LC_NUMERIC_MASK, "C", nullptr);
    return loc;
}
#endif
#endif

inline std::string_view trimAscii(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
        sv.remove_suffix(1);
    }
    return sv;
}

// Parses a finite decimal double strictly using C-locale '.' decimal separator.
// Rejects trailing junk, empty strings, hex floats (0x..), NaN, and Inf.
inline bool parseFiniteDouble(std::string_view raw, double &out) noexcept {
    std::string_view sv = trimAscii(raw);
    if (sv.empty() || sv.size() > 128) return false;

    // Normalize leading '+' because std::from_chars rejects leading '+' per C++17 spec.
    if (sv.front() == '+') {
        sv.remove_prefix(1);
        if (sv.empty()) return false;
    }

    size_t numStart = (sv.front() == '-') ? 1u : 0u;
    if (numStart >= sv.size()) return false;
    // First character of mantissa MUST be an ASCII digit or '.' (blocks "+ 0x10", "+ -5", "nan", "inf" uniformly on strtod_l too)
    char firstDigit = sv[numStart];
    if (!((firstDigit >= '0' && firstDigit <= '9') || firstDigit == '.')) {
        return false;
    }

    // Reject C99 hex float prefixes ("0x"/"-0x") consistently across all backends
    if (sv.size() >= numStart + 2 && sv[numStart] == '0' &&
        (sv[numStart + 1] == 'x' || sv[numStart + 1] == 'X')) {
        return false;
    }

    double val = 0.0;
#if LAZPLOT_HAS_FLOAT_FROM_CHARS
    const char *first = sv.data();
    const char *last = sv.data() + sv.size();
    auto res = std::from_chars(first, last, val);
    if (res.ec != std::errc() || res.ptr != last) return false;
#else
    char buf[132];
    std::memcpy(buf, sv.data(), sv.size());
    buf[sv.size()] = '\0';
    char *endPtr = nullptr;
    auto loc = cLocale();
    if (!loc) return false;
    errno = 0;
#if defined(_WIN32)
    val = _strtod_l(buf, &endPtr, loc);
#else
    val = strtod_l(buf, &endPtr, loc);
#endif
    if (errno == ERANGE || endPtr != buf + sv.size()) return false;
#endif
    if (!std::isfinite(val)) return false;
    out = val;
    return true;
}

// Formats a double using C-locale '.' decimal separator into outBuf.
// Falls back to general/scientific format if fixed notation would overflow bufSize.
// Returns number of bytes written (excluding null terminator).
inline size_t formatDoubleTo(double val, char *outBuf, size_t bufSize, int precision = 6) noexcept {
    if (!outBuf || bufSize < 2) return 0;
    if (!std::isfinite(val)) {
        outBuf[0] = '0';
        outBuf[1] = '\0';
        return 1;
    }
    if (precision < 0) precision = 0;
    if (precision > 12) precision = 12;

    // Snap sub-precision negative zero (e.g., -1e-9 at precision=6) to +0.0
    static constexpr double kPow10Neg[13] = {
        0.5, 5e-2, 5e-3, 5e-4, 5e-5, 5e-6, 5e-7, 5e-8, 5e-9, 5e-10, 5e-11, 5e-12, 5e-13
    };
    if (val < 0.0 && -val <= kPow10Neg[precision]) {
        val = 0.0;
    } else if (val == 0.0) {
        val = 0.0;
    }

#if LAZPLOT_HAS_FLOAT_TO_CHARS
    auto res = std::to_chars(outBuf, outBuf + bufSize - 1, val, std::chars_format::fixed, precision);
    if (res.ec == std::errc()) {
        *res.ptr = '\0';
        return static_cast<size_t>(res.ptr - outBuf);
    }
    auto resG = std::to_chars(outBuf, outBuf + bufSize - 1, val, std::chars_format::general, precision > 0 ? precision : 6);
    if (resG.ec == std::errc()) {
        *resG.ptr = '\0';
        return static_cast<size_t>(resG.ptr - outBuf);
    }
    outBuf[0] = '0';
    outBuf[1] = '\0';
    return 1;
#else
    auto loc = cLocale();
    if (!loc) {
        outBuf[0] = '0';
        outBuf[1] = '\0';
        return 1;
    }
    int n = -1;
#if defined(_WIN32)
    n = _snprintf_l(outBuf, bufSize, "%.*f", loc, precision, val);
    if (n < 0 || static_cast<size_t>(n) >= bufSize) {
        n = _snprintf_l(outBuf, bufSize, "%.*g", loc, precision > 0 ? precision : 6, val);
    }
#elif defined(__APPLE__)
    n = snprintf_l(outBuf, bufSize, loc, "%.*f", precision, val);
    if (n < 0 || static_cast<size_t>(n) >= bufSize) {
        n = snprintf_l(outBuf, bufSize, loc, "%.*g", precision > 0 ? precision : 6, val);
    }
#else
    locale_t prev = uselocale(loc);
    n = std::snprintf(outBuf, bufSize, "%.*f", precision, val);
    if (n < 0 || static_cast<size_t>(n) >= bufSize) {
        n = std::snprintf(outBuf, bufSize, "%.*g", precision > 0 ? precision : 6, val);
    }
    uselocale(prev);
#endif
    if (n < 0) {
        outBuf[0] = '0';
        outBuf[1] = '\0';
        return 1;
    }
    if (static_cast<size_t>(n) >= bufSize) {
        n = static_cast<int>(bufSize - 1);
        outBuf[n] = '\0';
    }
    return static_cast<size_t>(n);
#endif
}

inline std::string formatDouble(double val, int precision = 6) {
    char buf[64];
    size_t n = formatDoubleTo(val, buf, sizeof(buf), precision);
    return std::string(buf, n);
}

// Formats compactly (strips trailing fractional zeros after '.', never touching exponents).
inline std::string formatCompact(double val, int precision = 4) {
    char buf[64];
    size_t n = formatDoubleTo(val, buf, sizeof(buf), precision);
    std::string s(buf, n);
    if (s.find_first_of("eE") == std::string::npos && s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

} // namespace floatfmt
} // namespace lazplot
