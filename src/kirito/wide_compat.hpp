#ifndef KIRITO_WIDE_COMPAT_HPP
#define KIRITO_WIDE_COMPAT_HPP

// Text the operating system takes and gives back — file names, environment variables, the command line — as UTF-8 on
// every platform. POSIX passes such text as bytes, UTF-8 by convention, which a caller checks when they become a
// String. Windows keeps it as UTF-16: its narrow ("A") functions and the C runtime's narrow names read and write the
// ANSI code page, which loses every character outside it, and what a std::filesystem path makes of a std::string is
// up to the library (libstdc++ reads UTF-8, MSVC the code page). So on Windows all such text goes through the wide
// functions and the one conversion pair below.

#include <cstddef>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>

#include "common.hpp"   // requireUtf8, KiritoError

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace kirito::widecompat {

// The index of the first UTF-16 unit that is half of no surrogate pair, or npos. Windows allows one in a file name
// or a variable; it has no UTF-8 form. (Pure, so it is defined, and tested, on every platform.)
inline std::size_t firstUnpairedSurrogate(std::wstring_view w) {
    for (std::size_t i = 0; i < w.size(); ++i) {
        const auto u = static_cast<unsigned>(w[i]);
        if (u < 0xD800u || u > 0xDFFFu) continue;
        const bool pairs = u <= 0xDBFFu && i + 1 < w.size() && static_cast<unsigned>(w[i + 1]) >= 0xDC00u &&
                           static_cast<unsigned>(w[i + 1]) <= 0xDFFFu;
        if (!pairs) return i;
        ++i;
    }
    return std::wstring_view::npos;
}

#if defined(_WIN32)

// The length of text handed to the conversion functions, which count in `int`.
inline int systemLength(std::size_t size, std::string_view source) {
    if (size > static_cast<std::size_t>(std::numeric_limits<int>::max()))
        throw KiritoError(std::string(source) + " is too long for the system (" + std::to_string(size) + " units)");
    return static_cast<int>(size);
}

// UTF-8 as the system's UTF-16. Text from a String is UTF-8 already; other bytes throw as they would becoming one.
inline std::wstring toWide(std::string_view utf8, std::string_view source) {
    requireUtf8(utf8, source, 0);
    if (utf8.empty()) return std::wstring();
    const int len = systemLength(utf8.size(), source);
    const int n = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), len, nullptr, 0);
    if (n <= 0) throw KiritoError(std::string(source) + ": the system could not convert it to UTF-16");
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), len, wide.data(), n);
    return wide;
}

// The system's UTF-16 as UTF-8, `source` naming the text in the error when it has none.
inline std::string toUtf8(std::wstring_view wide, std::string_view source) {
    if (const std::size_t bad = firstUnpairedSurrogate(wide); bad != std::wstring_view::npos)
        throw KiritoError(decodeFailure("utf-16", source, " at unit " + std::to_string(bad), "unpaired surrogate"));
    if (wide.empty()) return std::string();
    const int len = systemLength(wide.size(), source);
    const int n = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), len, nullptr, 0, nullptr, nullptr);
    if (n <= 0) throw KiritoError(std::string(source) + ": the system could not convert it to UTF-8");
    std::string utf8(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), len, utf8.data(), n, nullptr, nullptr);
    return utf8;
}

// The system's text for a Win32 or Winsock error code, like strerror's: no trailing period or line break.
inline std::string systemErrorText(DWORD code) {
    wchar_t* text = nullptr;
    const DWORD n = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                         FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::string out = n > 0 ? toUtf8(std::wstring_view(text, n), "a system error message") : std::string();
    if (text) ::LocalFree(text);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    return out.empty() ? "system error " + std::to_string(code) : out;
}

#endif

// The file-system path that UTF-8 text names.
inline std::filesystem::path pathOf(std::string_view utf8) {
#if defined(_WIN32)
    return std::filesystem::path(toWide(utf8, "a path"));
#else
    return std::filesystem::path(utf8);
#endif
}

// A path as text: UTF-8 on Windows, the path's own bytes on POSIX (a caller that makes a String of them checks them).
// `source` names the path in the error when it has no UTF-8 form.
inline std::string pathText(const std::filesystem::path& p, [[maybe_unused]] std::string_view source) {
#if defined(_WIN32)
    return toUtf8(p.native(), source);
#else
    return p.string();
#endif
}

}  // namespace kirito::widecompat

namespace kirito {

// Why a system call failed, from the errno the C library left behind (an open, a write, a flush, a close, setenv).
inline std::string systemFailureReason(int err) {
    return err != 0 ? std::generic_category().message(err) : "the system gave no reason";
}

}  // namespace kirito

#endif
