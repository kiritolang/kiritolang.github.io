#ifndef KIRITO_ENV_COMPAT_HPP
#define KIRITO_ENV_COMPAT_HPP

// The process environment, the one piece of state all worker VMs share. Every read and write goes through
// envMutex(): glibc's getenv takes no lock, so a getenv beside another thread's setenv is a data race (setenv may
// move or free the string getenv returned). Names and values are UTF-8 text; on Windows they go through the wide
// functions (wide_compat.hpp), as the narrow ones read and write the ANSI code page.

#include <cerrno>
#include <cstdlib>
#include <cwchar>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "wide_compat.hpp"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
extern "C" char** environ;
#endif

namespace kirito {

// The environment is process-scoped, not VM-local, so this lock is the one legitimately shared global.
inline std::mutex& envMutex() { static std::mutex m; return m; }

// A name no variable can have: the systems refuse to set "" or a name holding '=' (setenv/unsetenv throw on
// them). glibc's getenv would still match "A=B" against the entry "A=B=C" and return part of A's value.
inline bool isSettableEnvironmentName(const std::string& name) {
    return !name.empty() && name.find('=') == std::string::npos;
}

// How an error names a variable whose value is not UTF-8 (a String cannot hold it).
inline std::string environmentVariableSource(const std::string& name) { return "the environment variable '" + name + "'"; }

// The value of an environment variable, or nullopt when it is not set; the caller holds envMutex(). On POSIX it is
// the variable's bytes (a caller that makes a String of them checks them). On Windows it comes from the Win32
// environment, the one environmentEntries lists and child processes inherit: the C runtime's copy cannot hold an
// empty value (_wputenv_s with "" removes the name), so _wgetenv would lose setenv(name, "").
inline std::optional<std::string> readEnvironmentVariable(const std::string& name) {
    if (!isSettableEnvironmentName(name)) return std::nullopt;
#if defined(_WIN32)
    const std::wstring wideName = widecompat::toWide(name, "an environment variable's name");
    std::wstring value;
    for (DWORD capacity = 1;;) {
        value.assign(capacity, L'\0');
        ::SetLastError(ERROR_SUCCESS);
        const DWORD n = ::GetEnvironmentVariableW(wideName.c_str(), value.data(), capacity);
        if (n == 0 && ::GetLastError() == ERROR_ENVVAR_NOT_FOUND) return std::nullopt;
        if (n < capacity) {                                    // n excludes the NUL when the value fit
            value.resize(n);
            return widecompat::toUtf8(value, environmentVariableSource(name));
        }
        capacity = n;                                          // n is the size needed, NUL included
    }
#else
    const char* v = std::getenv(name.c_str());
    return v ? std::optional<std::string>(v) : std::nullopt;
#endif
}

// readEnvironmentVariable for a caller that does not hold envMutex().
inline std::optional<std::string> readEnvironmentVariableLocked(const std::string& name) {
    std::lock_guard<std::mutex> lock(envMutex());
    return readEnvironmentVariable(name);
}

// Set a variable; the system's reason when it refuses (nullopt: set). The caller holds envMutex().
inline std::optional<std::string> writeEnvironmentVariable(const std::string& name, const std::string& value) {
#if defined(_WIN32)
    const std::wstring wideName = widecompat::toWide(name, "an environment variable's name");
    const std::wstring wideValue = widecompat::toWide(value, environmentVariableSource(name));
    // The C runtime's copy first, for C code that reads it; then the Win32 environment, which readEnvironmentVariable,
    // environmentEntries and child processes read. In this order: _wputenv_s also writes the Win32 environment, and
    // with an empty value it removes the name there.
    ::_wputenv_s(wideName.c_str(), wideValue.c_str());
    if (::SetEnvironmentVariableW(wideName.c_str(), wideValue.c_str()) != 0) return std::nullopt;
    return widecompat::systemErrorText(::GetLastError());
#else
    if (::setenv(name.c_str(), value.c_str(), 1) == 0) return std::nullopt;
    return systemFailureReason(errno);
#endif
}

// Remove a variable; removing one that is not set is no failure, as with POSIX unsetenv. False if the system refuses
// the name. The caller holds envMutex().
inline std::optional<std::string> removeEnvironmentVariable(const std::string& name) {
#if defined(_WIN32)
    const std::wstring wideName = widecompat::toWide(name, "an environment variable's name");
    if (::SetEnvironmentVariableW(wideName.c_str(), nullptr) == 0) {
        const DWORD err = ::GetLastError();
        if (err != ERROR_ENVVAR_NOT_FOUND) return widecompat::systemErrorText(err);
    }
    ::_wputenv_s(wideName.c_str(), L"");
    return std::nullopt;
#else
    if (::unsetenv(name.c_str()) == 0) return std::nullopt;   // EINVAL for "" or a name holding '='
    return systemFailureReason(errno);
#endif
}

// Every `name=value` entry of the environment, in its order; the caller holds envMutex(). On POSIX an entry is its
// bytes. On Windows it is UTF-8 (one with no UTF-8 form throws), and the list includes the hidden per-drive entries
// (`=C:=C:\dir`), whose name is empty.
inline std::vector<std::string> environmentEntries() {
    std::vector<std::string> out;
#if defined(_WIN32)
    const std::unique_ptr<wchar_t, decltype(&::FreeEnvironmentStringsW)> block(::GetEnvironmentStringsW(),
                                                                               &::FreeEnvironmentStringsW);
    for (const wchar_t* p = block.get(); p && *p; p += std::wcslen(p) + 1)
        out.push_back(widecompat::toUtf8(p, "the environment"));
#else
    for (char** e = environ; e && *e; ++e) out.emplace_back(*e);
#endif
    return out;
}

}  // namespace kirito

#endif
