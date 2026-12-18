#pragma once

#include <cstdlib>
#include <filesystem>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace lazplot {
namespace pathutil {

// Converts a UTF-8 std::string to std::filesystem::path cleanly on all platforms
// (using MultiByteToWideChar(CP_UTF8) on Windows instead of the ANSI codepage).
inline std::filesystem::path utf8ToPath(const std::string &utf8) {
    if (utf8.empty()) return {};
#ifdef _WIN32
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (wlen <= 0) return std::filesystem::path(utf8);
    std::wstring wide(static_cast<size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), wlen);
    return std::filesystem::path(std::move(wide));
#else
    return std::filesystem::path(utf8);
#endif
}

// Converts a std::filesystem::path back to a UTF-8 std::string cleanly on all platforms.
inline std::string pathToUtf8(const std::filesystem::path &p) {
#ifdef _WIN32
    const std::wstring &wide = p.native();
    if (wide.empty()) return {};
    int ulen = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return p.string();
    std::string utf8(static_cast<size_t>(ulen), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), ulen, nullptr, nullptr);
    return utf8;
#else
    return p.string();
#endif
}

// Reads an environment variable as a UTF-8 string (uses _wgetenv on Windows).
inline std::string getEnvUtf8(const char *asciiName) {
    if (!asciiName || !*asciiName) return {};
#ifdef _WIN32
    std::wstring wname;
    for (const char *p = asciiName; *p; ++p) wname.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    const wchar_t *wval = _wgetenv(wname.c_str());
    if (!wval || !*wval) return {};
    return pathToUtf8(std::filesystem::path(wval));
#else
    const char *val = std::getenv(asciiName);
    return (val && *val) ? std::string(val) : std::string();
#endif
}

} // namespace pathutil
} // namespace lazplot
