#ifndef KIRITO_STDLIB_PATH_HPP
#define KIRITO_STDLIB_PATH_HPP

#include <cstring>
#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "collections.hpp"
#include "env_compat.hpp"   // the temp-directory variables, read under envMutex
#include "native.hpp"
#include "wide_compat.hpp"  // paths as UTF-8 text on every platform

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#elif defined(__APPLE__)
#  include <mach-o/dyld.h>
#endif

namespace kirito {

// Absolute path of the running interpreter executable, or "" if it can't be determined. Exposed as
// path.executable (a filesystem location, so it lives in `path`) and used by `kpm` to locate the
// `ki` binary it should replace when self-updating Kirito.
inline std::string currentExecutablePath() {
#if defined(_WIN32)
    wchar_t buf[32768];
    DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (n == 0 || n >= std::size(buf)) return "";
    return widecompat::toUtf8(std::wstring_view(buf, n), "the path of the interpreter");
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return "";
    buf.resize(std::strlen(buf.c_str()));
    std::error_code ec;
    auto canon = std::filesystem::weakly_canonical(buf, ec);
    return ec ? buf : canon.string();
#else
    std::error_code ec;
    auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    return ec ? std::string() : p.string();
#endif
}

// The `path` module — Kirito's os.path + os filesystem surface. It is the single home for ALL path
// and filesystem operations, so callers never have to remember whether a helper lives in `io` or
// `sys`:
//   * pure path-string manipulation: join / dirname / basename / splitext
//   * read-only filesystem queries: exists / isfile / isdir / getsize / listdir / walk / getcwd
//   * filesystem mutation: mkdir / remove / rmtree / rename / chmod
// `io` owns only actual I/O (open/print/input/read/write, streams, BytesIO) — nothing that
// interprets, queries, or mutates the filesystem by path.
//
// The mutating ops are **strict by default** (they throw rather than silently no-op), with opt-in
// leniency: `mkdir(existok=False)` throws if the directory already exists; `remove`/`rmtree`
// (missingok=False) throw if the target does not exist. `mkdir`/`remove`/`rmtree` return a Bool
// (True = it did the work, False = the opt-in lenient no-op); `rename` returns None and throws on
// failure. The read-only listing helpers (`listdir`/`walk`) stay tolerant (a missing dir lists as []).
//
// Path strings use '/' on EVERY platform (results are identical cross-platform, unlike
// std::filesystem's '\' on Windows). A '\' in the input is still accepted as a separator by the
// splitting helpers, so native Windows paths (from path.getcwd/path.listdir) still split correctly.

// The message of an OS failure of `op` on `path`: it names the path, which the OS text alone does not.
inline std::string pathFailure(const char* op, const std::string& path, const std::error_code& ec) {
    return std::string(op) + ": '" + path + "': " + ec.message();
}

// Where a temporary directory may come from: an environment variable (`value` is nullopt when it is not set) or,
// last, the platform default.
struct TempDirectoryCandidate {
    std::string source;
    std::optional<std::string> value;
};

// The first candidate that names an existing directory, verbatim. When none does, the error lists every candidate
// and its value: a silent fallback to a directory the user did not choose (or /tmp on Windows) hides the mistake.
inline std::string firstTempDirectory(const char* op, const std::vector<TempDirectoryCandidate>& candidates) {
    std::string tried;
    for (const auto& c : candidates) {
        std::error_code ec;
        if (c.value && std::filesystem::is_directory(widecompat::pathOf(*c.value), ec)) return *c.value;
        tried += (tried.empty() ? "" : ", ") + c.source + (c.value ? " ('" + *c.value + "')" : " (not set)");
    }
    throw KiritoError(std::string(op) + ": none of these is an existing directory: " + tried);
}

// The directory the system names when no variable does: on Windows the one GetTempPathW gives, else /tmp.
inline std::optional<std::string> platformTempDirectory() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH + 1];
    const DWORD n = ::GetTempPathW(static_cast<DWORD>(std::size(buf)), buf);
    if (n == 0 || n >= std::size(buf)) return std::nullopt;
    std::string dir = widecompat::toUtf8(std::wstring_view(buf, n), "the system's temporary directory");
    if (dir.size() > 3 && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back();   // a drive root keeps its separator
    return dir;
#else
    return std::string("/tmp");
#endif
}

// The candidates in the order Python's tempfile and POSIX use them. The variables are read together, under
// envMutex, so a worker's concurrent sys.setenv cannot race the read.
inline std::vector<TempDirectoryCandidate> tempDirectoryCandidates() {
    std::vector<TempDirectoryCandidate> out;
    {
        std::lock_guard<std::mutex> lock(envMutex());
        for (const char* name : {"TMPDIR", "TMP", "TEMP"}) {
            std::optional<std::string> value = readEnvironmentVariable(name);
            if (value) requireUtf8(*value, environmentVariableSource(name), 0);
            out.push_back({name, std::move(value)});
        }
    }
    out.push_back({"the default", platformTempDirectory()});
    return out;
}

// A name the file system gave as a String: it must be UTF-8 like any other outside bytes (Linux allows any bytes
// but '/' and NUL in a name). `source` says where it was found.
inline std::string fileSystemText(const std::filesystem::path& p, const std::string& source) {
    return outsideText(widecompat::pathText(p, source), source, 0);
}

// The largest mode chmod takes: the permission bits plus setuid, setgid and sticky.
inline constexpr int64_t kMaxPathMode = 07777;

// The native-binding idiom below re-uses `vm` as a bound-lambda parameter that intentionally shadows
// the enclosing setup `vm` (same VM, by design). Silence -Wshadow for these mechanical bindings; it
// stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

class PathModule : public NativeModule {
public:
    std::string name() const override { return "path"; }

    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();
        // Funnel for every path argument: a NUL in the String would truncate the path at the OS
        // boundary, so it is refused here — also by the pure string ops, whose result is a path too.
        // `who` names the function and the parameter ("mkdir path") for a wrong-typed argument.
        auto pathArg = [](KiritoVM& vm, Handle h, const char* who) -> std::string {
            std::string p = Value(vm, h).asStringRef(who);
            requireNoNulPath(p, "path");
            return p;
        };

        // join(parts...) -> the parts joined with '/'. A later component that is absolute (starts
        // with '/') resets the result. Like os.path.join it needs at least one component (throws
        // otherwise). Variadic. (A leading '\' is NOT treated as absolute — only '/' resets.)
        m.fn("join", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "join");
            if (args.empty()) throw KiritoError("join expected at least one path component");
            std::string out = args[0].asStringRef("join part");
            requireNoNulPath(out, "join");
            for (std::size_t i = 1; i < a.size(); ++i) {
                std::string part = args[i].asStringRef("join part");
                requireNoNulPath(part, "join");
                if (!part.empty() && part[0] == '/') out = part;            // absolute resets
                else if (out.empty() || out.back() == '/') out += part;     // no double separator
                else out += "/" + part;
            }
            return Value(vm, out);
        });

        // dirname/basename/splitext are plain '/'- or '\'-based string ops (NOT std::filesystem,
        // whose separator and semantics are platform-dependent). They return literal substrings of
        // the input — they do not rewrite separators — so only basename (the final component) is
        // guaranteed free of a backslash; a '\' already inside a retained prefix is preserved.
        m.fn("dirname", {{"path", "String"}}, "String", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string p = pathArg(vm, a[0], "dirname path");
            std::size_t s = p.find_last_of("/\\");
            if (s == std::string::npos) return Value(vm, std::string());
            std::size_t end = s;   // strip the separator run back to the parent (os.path.dirname)
            while (end > 0 && (p[end - 1] == '/' || p[end - 1] == '\\')) --end;
            // an all-separator prefix is the root: keep one separator (dirname("/a") -> "/") rather
            // than dropping it to "".
            return Value(vm, end == 0 ? p.substr(0, s + 1) : p.substr(0, end));
        });
        m.fn("basename", {{"path", "String"}}, "String", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string p = pathArg(vm, a[0], "basename path");
            std::size_t s = p.find_last_of("/\\");
            return Value(vm, s == std::string::npos ? p : p.substr(s + 1));
        });
        m.fn("splitext", {{"path", "String"}}, "List", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string path = pathArg(vm, a[0], "splitext path");
            std::size_t sep = path.find_last_of("/\\");
            std::size_t baseStart = (sep == std::string::npos) ? 0 : sep + 1;
            // an extension dot must come AFTER at least one non-dot char in the final component, so a
            // whole leading run of dots is skipped — ".bashrc"/".."/"...x" have no extension, matching
            // os.path.splitext (its rule protects the leading dot *run*, not just the first char).
            std::size_t scan = baseStart;
            while (scan < path.size() && path[scan] == '.') ++scan;
            std::size_t dot = path.find_last_of('.');
            if (dot == std::string::npos || dot < scan)
                return List(vm, {path, std::string()});
            return List(vm, {path.substr(0, dot), path.substr(dot)});
        });

        // Filesystem queries. exists/isfile/isdir are tolerant (a missing/inaccessible path is simply
        // False, never a throw); getsize throws on a missing/non-regular file (there is no sensible
        // size to return).
        m.fn("exists", {{"path", "String"}}, "Bool", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::error_code ec;
            return Value(vm, std::filesystem::exists(widecompat::pathOf(pathArg(vm, a[0], "exists path")), ec));
        });
        m.fn("isfile", {{"path", "String"}}, "Bool", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::error_code ec;
            return Value(vm, std::filesystem::is_regular_file(widecompat::pathOf(pathArg(vm, a[0], "isfile path")), ec));
        });
        m.fn("isdir", {{"path", "String"}}, "Bool", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::error_code ec;
            return Value(vm, std::filesystem::is_directory(widecompat::pathOf(pathArg(vm, a[0], "isdir path")), ec));
        });
        m.fn("getsize", {{"path", "String"}}, "Integer", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const std::string p = pathArg(vm, a[0], "getsize path");
            std::error_code ec;
            auto sz = std::filesystem::file_size(widecompat::pathOf(p), ec);
            if (ec) throw KiritoError(pathFailure("getsize", p, ec));
            return Value(vm, static_cast<int64_t>(sz));
        });

        // listing (read-only, tolerant: a missing/inaccessible dir lists as []).
        m.fn("listdir", {{"path", "String"}}, "List", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            List out(vm);
            std::error_code ec;
            // Manual increment(ec): the range-for's operator++ THROWS on a mid-iteration error, which
            // would break the "tolerant: missing/inaccessible -> []" contract.
            const std::string dir = pathArg(vm, a[0], "listdir path");
            std::filesystem::directory_iterator it(widecompat::pathOf(dir), ec), end;
            for (; !ec && it != end; it.increment(ec))
                out.push(String(vm, fileSystemText(it->path().filename(), "a name in directory '" + dir + "'")));
            return out;
        });
        // walk(dir) -> every file path under dir, recursively (flattened; tolerant like listdir).
        m.fn("walk", {{"dir", "String"}}, "List", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            List out(vm);
            std::error_code ec;
            // recursive_directory_iterator's operator++ THROWS when it can't descend into a nested dir
            // (e.g. no read permission). increment(ec) reports the error instead; skip_permission_denied
            // keeps the walk going past an unreadable subtree rather than aborting the whole walk.
            auto opts = std::filesystem::directory_options::skip_permission_denied;
            const std::string dir = pathArg(vm, a[0], "walk dir");
            std::filesystem::recursive_directory_iterator it(widecompat::pathOf(dir), opts, ec), end;
            for (; !ec && it != end; it.increment(ec)) {
                std::error_code sec;
                if (it->is_regular_file(sec) && !sec)
                    out.push(String(vm, fileSystemText(it->path(), "a path under directory '" + dir + "'")));
            }
            return out;
        });
        // getcwd() of a directory that has been removed has no path to give: "" would join into a relative path.
        m.fn("getcwd", {}, "String", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            std::error_code ec;
            const std::filesystem::path cwd = std::filesystem::current_path(ec);
            if (ec) throw KiritoError("getcwd: " + ec.message());
            return String(vm, fileSystemText(cwd, "the current directory"));
        });
        // gettempdir() -> the first of TMPDIR, TMP, TEMP and the platform default that is an existing directory — a
        // stable scratch location to build temp file paths with path.join. A filesystem location, so
        // (like path.executable) it lives here in `path`, the single home for path/filesystem surface.
        m.fn("gettempdir", {}, "String", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return Value(vm, firstTempDirectory("gettempdir", tempDirectoryCandidates()));
        });
        // fasttemp() -> the FASTEST available scratch directory: a RAM-backed tmpfs where the OS
        // publishes one (Linux `/dev/shm`), otherwise the ordinary system temp dir. Portable and
        // best-effort — you get memory-speed temp I/O (useful for large intermediate files, e.g.
        // feeding a subprocess) without leaving the process, and it degrades transparently to
        // gettempdir() on macOS/Windows, which expose no public RAM disk. Same usage as gettempdir:
        // build a path with path.join(path.fasttemp(), name).
        m.fn("fasttemp", {}, "String", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
#if !defined(_WIN32)
            // Linux exposes a world-writable tmpfs at /dev/shm; prefer it when it is a real directory.
            std::error_code ec;
            if (std::filesystem::is_directory("/dev/shm", ec) && !ec)
                return Value(vm, std::string("/dev/shm"));
#endif
            return Value(vm, firstTempDirectory("fasttemp", tempDirectoryCandidates()));
        });
        // executable: absolute path of the running `ki` binary ("" if undeterminable) — a filesystem
        // location, used e.g. by kpm for self-replacement.
        m.value("executable", vm.makeString(outsideText(currentExecutablePath(), "the path of the interpreter", 0)));

        // --- mutation (strict by default: throw rather than silently no-op) ---
        // mkdir(path, existok=False) -> Bool: create the directory (and any missing parents). By
        // default THROWS if `path` already exists; existok=True instead returns False for an existing
        // directory. Returns True when it actually creates the directory.
        m.fn("mkdir", {{"path", "String"}, {"existok", "Bool", vm.makeBool(false)}}, "Bool",
             [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string p = pathArg(vm, a[0], "mkdir path");
            const std::filesystem::path fp = widecompat::pathOf(p);
            bool existok = Value(vm, a[1]).asBool("mkdir existok");
            std::error_code ec;
            if (std::filesystem::exists(fp, ec)) {
                if (!std::filesystem::is_directory(fp, ec)) throw KiritoError("mkdir: '" + p + "' exists and is not a directory");
                if (existok) return Value(vm, false);   // already existed — nothing created
                throw KiritoError("mkdir: '" + p + "' already exists (pass existok = True to ignore)");
            }
            std::filesystem::create_directories(fp, ec);
            if (ec) throw KiritoError(pathFailure("mkdir", p, ec));
            return Value(vm, true);
        });
        // remove(path, missingok=False) -> Bool: delete a file (or an EMPTY directory). By default
        // THROWS if the path does not exist; missingok=True instead returns False. Returns True when
        // it removes something. A non-empty directory throws ("directory not empty") — use rmtree.
        m.fn("remove", {{"path", "String"}, {"missingok", "Bool", vm.makeBool(false)}}, "Bool",
             [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string p = pathArg(vm, a[0], "remove path");
            bool missingok = Value(vm, a[1]).asBool("remove missingok");
            std::error_code ec;
            bool removed = std::filesystem::remove(widecompat::pathOf(p), ec);   // false = nothing was there (no error set)
            // A path below a file does not exist: Windows says so, POSIX remove() says ENOTDIR.
            if (ec == std::errc::not_a_directory) ec.clear();
            if (ec) throw KiritoError(pathFailure("remove", p, ec));
            if (!removed && !missingok)
                throw KiritoError("remove: '" + p + "' does not exist (pass missingok = True to ignore)");
            return Value(vm, removed);
        });
        // rmtree(path, missingok=False) -> Bool: recursively delete a directory and everything under
        // it (or a single file) — the recursive counterpart to remove (like rm -rf / shutil.rmtree). By
        // default THROWS if the path does not exist; missingok=True instead returns False. Returns True
        // when it removes something.
        m.fn("rmtree", {{"path", "String"}, {"missingok", "Bool", vm.makeBool(false)}}, "Bool",
             [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string p = pathArg(vm, a[0], "rmtree path");
            bool missingok = Value(vm, a[1]).asBool("rmtree missingok");
            std::error_code ec;
            auto count = std::filesystem::remove_all(widecompat::pathOf(p), ec);   // number of entries deleted (0 = absent)
            // As in remove: a path below a file does not exist, though POSIX remove_all says ENOTDIR.
            if (ec == std::errc::not_a_directory) { ec.clear(); count = 0; }
            if (ec) throw KiritoError(pathFailure("rmtree", p, ec));
            if (count == 0 && !missingok)
                throw KiritoError("rmtree: '" + p + "' does not exist (pass missingok = True to ignore)");
            return Value(vm, count > 0);
        });
        m.fn("rename", {{"src", "String"}, {"dst", "String"}}, "", [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const std::string src = pathArg(vm, a[0], "rename src");
            const std::string dst = pathArg(vm, a[1], "rename dst");
            std::error_code ec;
            std::filesystem::rename(widecompat::pathOf(src), widecompat::pathOf(dst), ec);
            if (ec) throw KiritoError("rename: '" + src + "' -> '" + dst + "': " + ec.message());
            return Value::None(vm);
        });
        // chmod(path, mode): set permission bits from a POSIX-style octal Integer (e.g. 0o755), which
        // maps onto std::filesystem::perms (POSIX on Unix; on Windows only the owner read/write bits
        // are meaningful). A mode outside 0..0o7777 throws: masking it would turn -1 into setuid +
        // setgid + sticky. An OS failure stays lenient (returns False; a missing file is False).
        m.fn("chmod", {{"path", "String"}, {"mode", "Integer"}}, "Bool",
             [pathArg](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const int64_t requested = Value(vm, a[1]).asInt("chmod mode");
            if (requested < 0 || requested > kMaxPathMode)
                throw KiritoError("chmod: mode must be between 0 and 0o7777 (4095), got " + std::to_string(requested));
            const auto mode = static_cast<unsigned>(requested);
            std::error_code ec;
            std::filesystem::permissions(widecompat::pathOf(pathArg(vm, a[0], "chmod path")), std::filesystem::perms(mode),
                                         std::filesystem::perm_options::replace, ec);
            return Value(vm, !ec);
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
