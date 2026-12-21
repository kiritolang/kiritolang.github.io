#ifndef KIRITO_STDLIB_SYS_HPP
#define KIRITO_STDLIB_SYS_HPP

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>

#include "builtins.hpp"
#include "bytes.hpp"      // argStringOrBytes / Bytes — binary stdin/stdout for createprocess/shell
#include "collections.hpp"
#include "native.hpp"
#include "proc_compat.hpp"
#include "stdlib_io.hpp"    // FileVal, flushed by exit()
#include "version.hpp"

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#elif defined(__APPLE__)
extern "C" char** environ;
#else
#  include <unistd.h>
extern "C" char** environ;
#endif

#ifdef KIRITO_GCOV_DUMP
// libgcov writes its counters from an atexit handler, which std::_Exit skips (CMake preset `coverage` sets this).
extern "C" void __gcov_dump(void);
#endif

namespace kirito {

// The process environment is a single global shared by ALL worker VMs (parallel runs one VM per OS
// thread). getenv returns a pointer that a concurrent setenv/unsetenv in another thread can free or
// rewrite — a data race / use-after-free. This one process-wide mutex serializes the four env entry
// points; env is the one legitimately-shared global (it is process-scoped, not VM-local).
inline std::mutex& envMutex() { static std::mutex m; return m; }

// A Kirito String may hold a NUL, but the OS takes NUL-terminated text: everything past the first NUL would
// be silently discarded, so that what was validated ("evil.sh\0.png") is not what is used ("evil.sh").
// The value of an environment variable, or nullopt when it is not set; the caller holds envMutex(). On Windows it
// comes from the Win32 environment, the one environ() lists and child processes inherit: the C runtime's copy
// cannot hold an empty value (_putenv_s with "" removes the name), so getenv there would lose setenv(name, "").
inline std::optional<std::string> readEnvironmentVariable(const std::string& name) {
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

inline void rejectNul(const std::string& s, const char* what) {
    if (s.find('\0') != std::string::npos) throw KiritoError(std::string(what) + " must not contain a NUL byte");
}

// Run an external program or shell command with optional cwd / stdin / timeout, returning a Dict
// {code, stdout, stderr}. Shared by sys.createprocess and sys.shell, whose callers have rejected NULs in what
// `invocation` was built from. A spawn failure or timeout becomes a clean catchable KiritoError.
inline Handle runExternalProcess(KiritoVM& vm, const proccompat::Invocation& invocation,
                                 Value cwdV, Value inputV, Value timeoutV, bool binary) {
    std::string cwd = cwdV.isNone() ? std::string() : cwdV.asStringRef("cwd");
    // `input` is delivered by length, so it may hold NULs.
    rejectNul(cwd, "createprocess/shell: cwd");
    // `input` accepts a String OR Bytes. A String is fed as its UTF-8 encoding (unchanged); a Bytes
    // is fed VERBATIM — the only way to hand a subprocess arbitrary binary (a String built from
    // Bytes.decode() would re-encode high bytes into multi-byte UTF-8 and corrupt a binary consumer
    // like ffmpeg). `binary=True` likewise returns stdout/stderr as raw Bytes instead of a String.
    std::string input = inputV.isNone() ? std::string() : argStringOrBytes(vm, inputV.handle(), "input");
    double timeout = timeoutV.isNone() ? 0.0 : timeoutV.asFloat("timeout");
    if (std::isnan(timeout)) throw KiritoError("createprocess/shell: timeout must not be NaN");
    if (timeout < 0) throw KiritoError("createprocess/shell: timeout must not be negative (0 means no limit)");
    proccompat::ProcResult r;
    try {
        r = proccompat::run(invocation, cwd, input, timeout);
    } catch (const proccompat::ProcError& e) {
        throw KiritoError(std::string(e.what()));
    }
    if (r.truncated)
        throw KiritoError("process produced more than 256 MiB of output (capture limit exceeded)");
    Dict d(vm);
    d.set("code", vm.makeInt(r.code));
    if (binary) {   // raw, byte-exact — the process's stdout/stderr bytes are preserved unmangled
        d.set("stdout", Bytes(vm, r.out));
        d.set("stderr", Bytes(vm, r.err));
    } else {        // default: a String (UTF-8 storage) — back-compat with every existing caller
        d.set("stdout", Value(vm, r.out));
        d.set("stderr", Value(vm, r.err));
    }
    return d;
}

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

// The `sys` module: process environment and platform facilities. Environment access is portable
// (getenv plus a platform setter); no global Kirito state — everything goes through the VM.
class SysModule : public NativeModule {
public:
    std::string name() const override { return "sys"; }

    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();

        // platform name, as a value.
#if defined(_WIN32)
        m.value("platform", vm.makeString("windows"));
#elif defined(__APPLE__)
        m.value("platform", vm.makeString("darwin"));
#else
        m.value("platform", vm.makeString("linux"));
#endif

        // CPU architecture, normalised to the names used in release-asset filenames (ki-<os>-<arch>).
#if defined(__x86_64__) || defined(_M_X64) || defined(_M_AMD64)
        m.value("arch", vm.makeString("x64"));
#elif defined(__aarch64__) || defined(_M_ARM64)
        m.value("arch", vm.makeString("arm64"));
#elif defined(__i386__) || defined(_M_IX86)
        m.value("arch", vm.makeString("x86"));
#else
        m.value("arch", vm.makeString("unknown"));
#endif

        // The Kirito interpreter version (semver string). The absolute path of the running binary is
        // path.executable (a filesystem location, so it lives in `path`, not here).
        m.value("version", vm.makeString(kVersion));

        m.fn("getenv", {{"name", "String"}, {"default", "", vm.none()}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // getenv(name[, default]) -> String, or default/None if unset.
            Args args(vm, a, "getenv");
            std::string name = args[0].asStringRef("getenv");
            rejectNul(name, "getenv: the name");
            std::lock_guard<std::mutex> lk(envMutex());  // copy the value before another thread frees it
            const std::optional<std::string> v = readEnvironmentVariable(name);
            if (v) return Value(vm, *v);
            return args.opt(1, Value::None(vm));
        });

        m.fn("setenv", {{"name", "String"}, {"value", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "setenv");
            std::string name = args[0].asStringRef("setenv");
            std::string value = args[1].asStringRef("setenv");
            rejectNul(name, "setenv: the name");
            rejectNul(value, "setenv: the value");
            std::lock_guard<std::mutex> lk(envMutex());
#if defined(_WIN32)
            // The C runtime's copy first, for C code that reads it; then the Win32 environment, which getenv,
            // environ() and child processes read. In this order: _putenv_s also writes the Win32 environment,
            // and with an empty value it removes the name there.
            ::_putenv_s(name.c_str(), value.c_str());
            bool ok = ::SetEnvironmentVariableA(name.c_str(), value.c_str()) != 0;
#else
            bool ok = ::setenv(name.c_str(), value.c_str(), 1) == 0;
#endif
            if (!ok) throw KiritoError("setenv failed for '" + name + "'");
            return Value::None(vm);
        });

        m.fn("unsetenv", {{"name", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string name = Args(vm, a, "unsetenv")[0].asStringRef("unsetenv");
            rejectNul(name, "unsetenv: the name");
            std::lock_guard<std::mutex> lk(envMutex());
#if defined(_WIN32)
            // Removing a variable that is not set is no failure, as with POSIX unsetenv.
            bool ok = ::SetEnvironmentVariableA(name.c_str(), nullptr) != 0 ||
                      ::GetLastError() == ERROR_ENVVAR_NOT_FOUND;
            if (ok) ::_putenv_s(name.c_str(), "");
#else
            bool ok = ::unsetenv(name.c_str()) == 0;   // EINVAL for "" or a name holding '='
#endif
            if (!ok) throw KiritoError("unsetenv failed for '" + name + "'");
            return Value::None(vm);
        });

        // environ() -> Dict of all environment variables.
        m.fn("environ", {}, "Dict", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            Dict d(vm);
            std::lock_guard<std::mutex> lk(envMutex());  // a concurrent setenv must not rewrite mid-walk
#if defined(_WIN32)
            LPCH block = ::GetEnvironmentStringsA();
            if (block) {
                for (LPCH p = block; *p; p += std::strlen(p) + 1) {
                    std::string entry(p);
                    std::size_t eq = entry.find('=');
                    if (eq != std::string::npos && eq > 0) d.set(entry.substr(0, eq), Value(vm, entry.substr(eq + 1)));
                }
                ::FreeEnvironmentStringsA(block);
            }
#else
            if (environ) {
                for (char** e = environ; *e; ++e) {
                    std::string entry(*e);
                    std::size_t eq = entry.find('=');
                    if (eq != std::string::npos) d.set(entry.substr(0, eq), Value(vm, entry.substr(eq + 1)));
                }
            }
#endif
            return d;
        });

        m.fn("exit", {{"code", "Integer", vm.makeInt(0)}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // None/no-arg -> 0; an Integer -> that status; anything else is treated as
            // an error message printed to stderr with status 1 (rather than silently exiting 0, which
            // would mask a failure).
            // A10-2: plain std::exit() runs atexit handlers + static destructors, which — when called
            // from a `parallel` worker thread while siblings are still live (incl. the dispatcher whose
            // dtor joins them) — DEADLOCKS the process ~half the time. Flush the output streams
            // ourselves and then std::_Exit(), which terminates immediately without running those
            // destructors, so the exit is deterministic from any thread (the OS reclaims the rest).
            auto doExit = [&vm](int code) {
                // Nothing is destroyed, so data still buffered in this VM's open files must be written here.
                const bool written = flushOutput(vm);
                std::fflush(nullptr);   // flush every open C stdio stream too
#ifdef KIRITO_GCOV_DUMP
                __gcov_dump();
#endif
                std::_Exit(written ? code : 1);
            };
            if (a.empty()) doExit(0);
            const Object& o = vm.arena().deref(a[0]);
            if (o.kind() == ValueKind::None) doExit(0);
            if (o.kind() == ValueKind::Integer) doExit(static_cast<int>(static_cast<const IntVal&>(o).value()));
            std::fprintf(stderr, "%s\n", vm.stringify(a[0]).c_str());
            doExit(1);
            return Value::None(vm);  // unreachable
        });

        // traceback() -> the call chain of the MOST RECENT error this VM unwound, as a
        // String ("" if none yet). Useful inside a `catch` to see where the exception came from (which
        // file / function / line, innermost last). The traceback is VM-local — it reflects only errors
        // thrown in this VM, and is replaced by each new caught error.
        m.fn("traceback", {}, "String", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return Value(vm, formatTraceback(vm.lastTraceback()));
        });

        // --- running external programs (NOT the `parallel` worker-VM model) -----------------------
        // createprocess(args, cwd=None, input="", timeout=None, binary=False) -> {code, stdout,
        // stderr}. Runs a program DIRECTLY by its argument vector (args[0] is the program, found on
        // PATH) — no shell, so arguments are passed verbatim with no quoting/expansion/injection.
        // stdout & stderr are captured; `input` (a String OR Bytes) is fed on stdin; a positive
        // `timeout` (seconds) kills it and throws. `binary=True` returns stdout/stderr as raw Bytes
        // (byte-exact) instead of a String — pass a Bytes `input` + binary=True for binary pipelines.
        m.fn("createprocess",
             {{"args", "List"}, {"cwd", "", vm.none()}, {"input", "", vm.makeString("")}, {"timeout", "", vm.none()},
              {"binary", "Bool", vm.makeBool(false)}},
             "Dict", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "createprocess");
            if (!args[0].isList())
                throw KiritoError("createprocess: args must be a List of Strings (the program and its arguments)");
            std::vector<std::string> argv;
            for (Value e : args[0].items()) argv.push_back(e.asStringRef("createprocess argument"));
            if (argv.empty()) throw KiritoError("createprocess: args must be a non-empty List (the program and its arguments)");
            for (const auto& s : argv) rejectNul(s, "createprocess/shell: an argument");
            return runExternalProcess(vm, proccompat::programInvocation(argv), args.opt(1, Value::None(vm)), args.opt(2, Value(vm, "")),
                                      args.opt(3, Value::None(vm)), args.opt(4, Value(vm, false)).asBool("binary"));
        });

        // shell(command, cwd=None, input="", timeout=None) -> {code, stdout, stderr}. Runs `command`
        // through the system shell (/bin/sh -c on POSIX, cmd.exe /d /s /c on Windows), so shell features
        // (pipes, redirection, globbing, scripts) work. Capture the output with sys.shell(cmd)["stdout"].
        m.fn("shell",
             {{"command", "String"}, {"cwd", "", vm.none()}, {"input", "", vm.makeString("")}, {"timeout", "", vm.none()},
              {"binary", "Bool", vm.makeBool(false)}},
             "Dict", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "shell");
            std::string cmd = args[0].asStringRef("shell");
            rejectNul(cmd, "createprocess/shell: an argument");
            return runExternalProcess(vm, proccompat::shellInvocation(cmd), args.opt(1, Value::None(vm)), args.opt(2, Value(vm, "")),
                                      args.opt(3, Value::None(vm)), args.opt(4, Value(vm, false)).asBool("binary"));
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
