#ifndef KIRITO_STDLIB_SYS_HPP
#define KIRITO_STDLIB_SYS_HPP

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <system_error>

#include "builtins.hpp"
#include "bytes.hpp"      // argStringOrBytes / Bytes — binary stdin/stdout for createprocess/shell
#include "collections.hpp"
#include "env_compat.hpp"  // envMutex and the environment's reads and writes
#include "native.hpp"
#include "proc_compat.hpp"
#include "stdlib_io.hpp"    // FileVal, flushed by exit()
#include "version.hpp"

#ifdef KIRITO_GCOV_DUMP
// libgcov writes its counters from an atexit handler, which std::_Exit skips (CMake preset `coverage` sets this).
extern "C" void __gcov_dump(void);
#endif

namespace kirito {

// A Kirito String may hold a NUL, but the OS takes NUL-terminated text: everything past the first NUL would
// be silently discarded, so that what was validated ("evil.sh\0.png") is not what is used ("evil.sh").
inline void rejectNul(const std::string& s, const char* what) {
    if (s.find('\0') != std::string::npos) throw KiritoError(std::string(what) + " must not contain a NUL byte");
}

// Run an external program or shell command with optional cwd / stdin / timeout, returning a Dict
// {code, stdout, stderr}. Shared by sys.createprocess and sys.shell (`fn`), whose callers have rejected NULs in what
// `invocation` was built from; `what` is the program or the command, as a timeout names it. A spawn failure or
// timeout becomes a clean catchable KiritoError.
inline Handle runExternalProcess(KiritoVM& vm, const std::string& fn, const proccompat::Invocation& invocation,
                                 const std::string& what, Value cwdV, Value inputV, Value timeoutV, bool binary) {
    std::string cwd = cwdV.isNone() ? std::string() : cwdV.asStringRef((fn + " cwd").c_str());
    // `input` is delivered by length, so it may hold NULs.
    rejectNul(cwd, "createprocess/shell: cwd");
    // None is this process's directory; "" names no directory at all, on every system (proccompat::run reads an
    // empty cwd as "none given", so it would otherwise run in this process's directory unnoticed).
    if (!cwdV.isNone() && cwd.empty())
        throw KiritoError("failed to change directory to '': " + std::generic_category().message(ENOENT));
    // `input` accepts a String OR Bytes. A String is fed as its UTF-8 encoding (unchanged); a Bytes
    // is fed VERBATIM — the only way to hand a subprocess arbitrary binary (a String built from
    // Bytes.decode() would re-encode high bytes into multi-byte UTF-8 and corrupt a binary consumer
    // like ffmpeg). `binary=True` likewise returns stdout/stderr as raw Bytes instead of a String.
    std::string input = inputV.isNone() ? std::string() : argStringOrBytes(vm, inputV.handle(), fn + " input");
    double timeout = timeoutV.isNone() ? 0.0 : timeoutV.asFloat((fn + " timeout").c_str());
    if (std::isnan(timeout)) throw KiritoError("createprocess/shell: timeout must not be NaN");
    if (timeout < 0) throw KiritoError("createprocess/shell: timeout must not be negative (0 means no limit)");
    proccompat::ProcResult r;
    try {
        r = proccompat::run(invocation, cwd, input, timeout);
    } catch (const proccompat::ProcTimeout&) {
        throw KiritoError(fn + ": '" + what + "' timed out after " + timeoutV.str() + " seconds");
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
    } else {        // default: a String, so the output must be UTF-8
        d.set("stdout", Value(vm, outsideText(std::move(r.out), "the process's stdout", 0)));
        d.set("stderr", Value(vm, outsideText(std::move(r.err), "the process's stderr", 0)));
    }
    return d;
}

// Why setenv/unsetenv (`fn`) failed for `name`: a name the system never takes (empty, or holding '=') says so, as the
// system's own reason for it ("Invalid argument") does not tell which argument; any other failure gives that reason.
inline std::string environmentWriteFailure(const std::string& fn, const std::string& name, const std::string& reason) {
    const bool invalidName = name.empty() || name.find('=') != std::string::npos;
    return fn + " failed for '" + name + "': " +
           (invalidName ? std::string("invalid name (a name must be non-empty and hold no '=')") : reason);
}

// Environment variables are outside bytes: a name or value that is not UTF-8 throws, naming the variable (a name
// that is not UTF-8 cannot be quoted in the message, which must itself be text).
inline void setEnvironmentEntry(KiritoVM& vm, Dict& d, const std::string& entry, std::size_t eq) {
    std::string name = outsideText(entry.substr(0, eq), "an environment variable's name", 0);
    std::string value = outsideText(entry.substr(eq + 1), environmentVariableSource(name), 0);
    d.set(String(vm, std::move(name)), String(vm, std::move(value)));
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
            std::string name = args[0].asStringRef("getenv name");
            rejectNul(name, "getenv: the name");
            const std::optional<std::string> v = readEnvironmentVariableLocked(name);
            if (v) return detail::makeKnownString(vm, outsideText(*v, environmentVariableSource(name), 0));
            return args.opt(1, Value::None(vm));
        });

        m.fn("setenv", {{"name", "String"}, {"value", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "setenv");
            std::string name = args[0].asStringRef("setenv name");
            std::string value = args[1].asStringRef("setenv value");
            rejectNul(name, "setenv: the name");
            rejectNul(value, "setenv: the value");
            std::lock_guard<std::mutex> lk(envMutex());
            if (const auto why = writeEnvironmentVariable(name, value)) throw KiritoError(environmentWriteFailure("setenv", name, *why));
            return Value::None(vm);
        });

        m.fn("unsetenv", {{"name", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string name = Args(vm, a, "unsetenv")[0].asStringRef("unsetenv name");
            rejectNul(name, "unsetenv: the name");
            std::lock_guard<std::mutex> lk(envMutex());
            if (const auto why = removeEnvironmentVariable(name)) throw KiritoError(environmentWriteFailure("unsetenv", name, *why));
            return Value::None(vm);
        });

        // environ() -> Dict of all environment variables.
        m.fn("environ", {}, "Dict", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            Dict d(vm);
            std::lock_guard<std::mutex> lk(envMutex());  // a concurrent setenv must not rewrite mid-walk
            for (const std::string& entry : environmentEntries()) {
                const std::size_t eq = entry.find('=');
                // A name is never empty: Windows lists its per-drive directories as `=C:=C:\dir`.
                if (eq != std::string::npos && eq > 0) setEnvironmentEntry(vm, d, entry, eq);
            }
            return d;
        });

        m.fn("exit", {{"code", "", vm.makeInt(0)}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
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

        // gccollect() -> None: a full collection of this VM now, so a test (or a program between phases) can reclaim
        // garbage at a known point instead of waiting for the allocation-driven cadence. Every live value of a call in
        // progress is a root (operand stacks, natives' RootScopes), so collecting here is as safe as at any allocation.
        m.fn("gccollect", {}, "", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            vm.collectGarbage();
            return vm.none();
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
            return runExternalProcess(vm, "createprocess", proccompat::programInvocation(argv), argv[0],
                                      args.opt(1, Value::None(vm)), args.opt(2, Value(vm, "")), args.opt(3, Value::None(vm)),
                                      args.opt(4, Value(vm, false)).asBool("createprocess binary"));
        });

        // shell(command, cwd=None, input="", timeout=None) -> {code, stdout, stderr}. Runs `command`
        // through the system shell (/bin/sh -c on POSIX, cmd.exe /d /s /c on Windows), so shell features
        // (pipes, redirection, globbing, scripts) work. Capture the output with sys.shell(cmd)["stdout"].
        m.fn("shell",
             {{"command", "String"}, {"cwd", "", vm.none()}, {"input", "", vm.makeString("")}, {"timeout", "", vm.none()},
              {"binary", "Bool", vm.makeBool(false)}},
             "Dict", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "shell");
            std::string cmd = args[0].asStringRef("shell command");
            rejectNul(cmd, "createprocess/shell: an argument");
            return runExternalProcess(vm, "shell", proccompat::shellInvocation(cmd), cmd, args.opt(1, Value::None(vm)),
                                      args.opt(2, Value(vm, "")), args.opt(3, Value::None(vm)),
                                      args.opt(4, Value(vm, false)).asBool("shell binary"));
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
