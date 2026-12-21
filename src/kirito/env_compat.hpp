#ifndef KIRITO_ENV_COMPAT_HPP
#define KIRITO_ENV_COMPAT_HPP

// Reading the process environment, the one piece of state all worker VMs share. Every read and write goes
// through envMutex(): glibc's getenv takes no lock, so a getenv beside another thread's setenv is a data race
// (setenv may move or free the string getenv returned).

#include <cstdlib>
#include <mutex>
#include <optional>
#include <string>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace kirito {

// The environment is process-scoped, not VM-local, so this lock is the one legitimately shared global.
inline std::mutex& envMutex() { static std::mutex m; return m; }

// A name no variable can have: the systems refuse to set "" or a name holding '=' (setenv/unsetenv throw on
// them). glibc's getenv would still match "A=B" against the entry "A=B=C" and return part of A's value.
inline bool isSettableEnvironmentName(const std::string& name) {
    return !name.empty() && name.find('=') == std::string::npos;
}

// The value of an environment variable, or nullopt when it is not set; the caller holds envMutex(). On Windows it
// comes from the Win32 environment, the one environ() lists and child processes inherit: the C runtime's copy
// cannot hold an empty value (_putenv_s with "" removes the name), so getenv there would lose setenv(name, "").
inline std::optional<std::string> readEnvironmentVariable(const std::string& name) {
    if (!isSettableEnvironmentName(name)) return std::nullopt;
#if defined(_WIN32)
    std::string value;
    for (DWORD capacity = 1;;) {
        value.assign(capacity, '\0');
        ::SetLastError(ERROR_SUCCESS);
        const DWORD n = ::GetEnvironmentVariableA(name.c_str(), value.data(), capacity);
        if (n == 0 && ::GetLastError() == ERROR_ENVVAR_NOT_FOUND) return std::nullopt;
        if (n < capacity) { value.resize(n); return value; }   // n excludes the NUL when the value fit
        capacity = n;                                          // n is the size needed, NUL included
    }
#else
    const char* v = std::getenv(name.c_str());
    return v ? std::optional<std::string>(v) : std::nullopt;
#endif
}

// How an error names a variable whose value is not UTF-8 (a String cannot hold it).
inline std::string environmentVariableSource(const std::string& name) { return "the environment variable '" + name + "'"; }

// readEnvironmentVariable for a caller that does not hold envMutex().
inline std::optional<std::string> readEnvironmentVariableLocked(const std::string& name) {
    std::lock_guard<std::mutex> lock(envMutex());
    return readEnvironmentVariable(name);
}

}  // namespace kirito

#endif
