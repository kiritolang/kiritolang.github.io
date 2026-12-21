#ifndef KIRITO_PROC_COMPAT_HPP
#define KIRITO_PROC_COMPAT_HPP

// Cross-platform child-process execution: run a program (given as an argv vector) or a shell command with optional
// stdin, capturing its stdout, stderr and exit code. The platform-specific bits (fork+execvp+pipe
// on POSIX; CreateProcessW+CreatePipe on Windows) live behind a single run() so the `sys` module —
// and therefore Kirito code — is identical on every platform. Mirrors net_compat.hpp's structure.
//
// stdin, stdout and stderr are served at the same time (poll on POSIX, a thread each on Windows), so a
// child that fills one pipe while we feed or read another can never deadlock. A positive timeout covers
// the whole run — until the child has exited AND its output is closed, which a program it left behind can
// hold open — and then kills the process group / job and throws. The child inherits only its three standard
// streams. This is for running EXTERNAL programs (ffmpeg, a shell, ...), NOT the `parallel` worker-VM model.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <atomic>
#  include <condition_variable>
#  include <mutex>
#  include <windows.h>
#else
#  include <array>
#  include <cerrno>
#  include <climits>
#  include <csignal>
#  include <cstring>
#  include <fcntl.h>
#  include <poll.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  if defined(__linux__)
#    include <sys/syscall.h>
#  endif
#endif

namespace kirito::proccompat {

struct ProcResult {
    int code = 0;
    std::string out;
    std::string err;
    bool truncated = false;   // a captured stream hit kMaxCapture and was cut off
};

// Cap on captured stdout/stderr: a runaway child could otherwise use up the memory. Past the cap we stop
// storing but keep draining (so the child can't deadlock on a full pipe) and report truncation; the caller
// turns it into a clean catchable error.
inline constexpr std::size_t kMaxCapture = 256ull * 1024 * 1024;

// Append up to the cap; false if something was dropped.
inline bool capture(std::string& out, const char* data, std::size_t n) {
    const std::size_t kept = std::min(n, kMaxCapture - out.size());
    out.append(data, kept);
    return kept == n;
}

// Spawn failure (program not found, etc.) or timeout; the `sys` glue maps it to a KiritoError.
struct ProcError : std::runtime_error {
    explicit ProcError(const std::string& m) : std::runtime_error(m) {}
};

// What run() starts, in the form the system takes it. POSIX passes an argument vector. On Windows every program
// splits one command line itself, and cmd.exe does not follow the quoting rules the other programs share, so a
// shell command must reach it verbatim: quoting it as an argument would turn its own quotes into \".
// Built by programInvocation (a program and its arguments) or shellInvocation (a command for the system shell).
struct Invocation {
    std::string program;                 // named in "failed to start" messages
#if defined(_WIN32)
    std::wstring commandLine;
#else
    std::vector<std::string> argv;
#endif
};

// The time limit of one run, counted from its construction; `seconds` <= 0 means no limit.
class Deadline {
public:
    explicit Deadline(double seconds) : limit_(seconds), start_(Clock::now()) {}
    bool passed() const { return limit_ > 0 && remaining() <= 0; }
    // The milliseconds left, rounded up and at most `most`; `unlimited` if there is no limit.
    template <typename Ms>
    Ms remainingMs(Ms most, Ms unlimited) const {
        if (!(limit_ > 0)) return unlimited;
        const double ms = std::ceil(std::max(remaining(), 0.0) * 1000.0);
        return ms < static_cast<double>(most) ? static_cast<Ms>(ms) : most;
    }

private:
    using Clock = std::chrono::steady_clock;
    double remaining() const { return limit_ - std::chrono::duration<double>(Clock::now() - start_).count(); }
    double limit_;
    Clock::time_point start_;
};

#if defined(_WIN32)

inline std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
inline std::string wideToUtf8(const wchar_t* w, int len) {
    if (len <= 0) return std::string();
    int n = ::WideCharToMultiByte(CP_UTF8, 0, w, len, nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, w, len, s.data(), n, nullptr, nullptr);
    return s;
}
// Quote one argument per the rules CommandLineToArgvW uses, so a round-trip recovers the exact argv
// (the standard "everyone quotes the wrong way" algorithm: double the run of backslashes that
// precedes an embedded quote, and the trailing run before the closing quote).
inline std::wstring quoteArgW(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    for (std::size_t i = 0;; ++i) {
        unsigned bs = 0;
        while (i < arg.size() && arg[i] == L'\\') { ++i; ++bs; }
        if (i >= arg.size()) { out.append(bs * 2, L'\\'); break; }
        if (arg[i] == L'"') { out.append(bs * 2 + 1, L'\\'); out.push_back(L'"'); }
        else { out.append(bs, L'\\'); out.push_back(arg[i]); }
    }
    out.push_back(L'"');
    return out;
}
inline Invocation programInvocation(const std::vector<std::string>& argv) {
    if (argv.empty()) throw ProcError("empty argument list");
    std::wstring commandLine;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        if (i) commandLine.push_back(L' ');
        commandLine += quoteArgW(utf8ToWide(argv[i]));
    }
    return Invocation{argv[0], std::move(commandLine)};
}
// /s: cmd.exe removes exactly the outer quotes and runs the rest as typed, whatever quotes the command holds
// (without it, a command with more than two quotes loses its first and last one). /d: no AutoRun commands
// from the registry, so the command runs the same on every machine.
inline Invocation shellInvocation(const std::string& command) {
    return Invocation{"cmd.exe", L"cmd.exe /d /s /c \"" + utf8ToWide(command) + L"\""};
}

// The system's text for a Win32 error code, like strerror's: no trailing period or line break.
inline std::string systemErrorText(DWORD code) {
    wchar_t* text = nullptr;
    const DWORD n = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                         FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::string out = n > 0 ? wideToUtf8(text, static_cast<int>(n)) : std::string();
    if (text) ::LocalFree(text);
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '.'))
        out.pop_back();
    return out.empty() ? "system error " + std::to_string(code) : out;
}

inline void drainHandle(HANDLE h, std::string& out, std::atomic<bool>& truncated) {
    char buf[65536];
    DWORD n = 0;
    bool store = true;
    while (::ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) {
        if (!store) continue;                        // keep reading (don't deadlock the child), discard
        try { store = capture(out, buf, n); }
        catch (...) { store = false; }               // a bad_alloc must never escape the drain thread
        if (!store) truncated = true;
    }
}

inline ProcResult run(const Invocation& invocation, const std::string& cwd,
                      const std::string& input, double timeoutSecs) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr, errR = nullptr, errW = nullptr;
    if (!::CreatePipe(&inR, &inW, &sa, 0) || !::CreatePipe(&outR, &outW, &sa, 0) ||
        !::CreatePipe(&errR, &errW, &sa, 0)) {
        for (HANDLE h : {inR, inW, outR, outW, errR, errW}) if (h) ::CloseHandle(h);
        throw ProcError("CreatePipe failed");
    }
    // The parent's own ends must not be inherited by the child.
    ::SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(errR, HANDLE_FLAG_INHERIT, 0);

    // Inherit exactly the three child-side ends. Without this list the child would also get every other
    // inheritable handle: open files, sockets, and the pipes of children that other threads are starting.
    HANDLE inherited[] = {inR, outW, errW};
    SIZE_T attrSize = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<unsigned char> attrBuf(attrSize);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    bool attrsReady = ::InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize) != 0;
    if (!attrsReady || !::UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                                    sizeof(inherited), nullptr, nullptr)) {
        const DWORD e = ::GetLastError();
        if (attrsReady) ::DeleteProcThreadAttributeList(attrs);
        for (HANDLE h : {inR, inW, outR, outW, errR, errW}) ::CloseHandle(h);
        throw ProcError("failed to start '" + invocation.program + "': " + systemErrorText(e));
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = inR;
    si.StartupInfo.hStdOutput = outW;
    si.StartupInfo.hStdError = errW;
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi{};

    std::vector<wchar_t> cmdbuf(invocation.commandLine.begin(), invocation.commandLine.end());
    cmdbuf.push_back(L'\0');  // CreateProcessW requires a mutable buffer
    std::wstring cwdW = utf8ToWide(cwd);

    // A Job Object with KILL_ON_JOB_CLOSE is the Windows analogue of a POSIX process group: assigning
    // the child to it makes a timeout's TerminateJobObject kill the ENTIRE process tree (grandchildren
    // included), so a surviving grandchild can't keep the stdout/stderr pipes open and hang the drain
    // threads. Create the child SUSPENDED, assign it, then resume — no window where it could spawn a
    // child before being placed in the job.
    HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
        jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        ::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
    }
    BOOL ok = ::CreateProcessW(nullptr, cmdbuf.data(), nullptr, nullptr, TRUE,
                               CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT,
                               nullptr, cwd.empty() ? nullptr : cwdW.c_str(), &si.StartupInfo, &pi);
    const DWORD startError = ok ? 0 : ::GetLastError();
    ::DeleteProcThreadAttributeList(attrs);
    ::CloseHandle(inR); ::CloseHandle(outW); ::CloseHandle(errW);  // child-side ends, parent is done with them
    if (!ok) {
        const DWORD e = startError;
        if (job) ::CloseHandle(job);
        ::CloseHandle(inW); ::CloseHandle(outR); ::CloseHandle(errR);
        // A bad `cwd` fails the whole CreateProcessW as ERROR_DIRECTORY / ERROR_PATH_NOT_FOUND; report
        // it as a directory error rather than blaming the program (mirrors the POSIX chdir/exec split).
        if (!cwd.empty() && (e == ERROR_DIRECTORY || e == ERROR_PATH_NOT_FOUND))
            throw ProcError("failed to change directory to '" + cwd + "': " + systemErrorText(e));
        throw ProcError("failed to start '" + invocation.program + "': " + systemErrorText(e));
    }
    if (job) ::AssignProcessToJobObject(job, pi.hProcess);
    const Deadline deadline(timeoutSecs);
    ::ResumeThread(pi.hThread);

    ProcResult res;
    std::atomic<bool> trunc{false};
    // The output threads report their end here, as the child may exit long before its output is closed.
    std::mutex doneMutex;
    std::condition_variable doneCv;
    int draining = 2;
    auto drain = [&](HANDLE h, std::string& out) {
        drainHandle(h, out, trunc);
        std::lock_guard<std::mutex> lock(doneMutex);
        --draining;
        doneCv.notify_one();
    };
    std::thread tout([&] { drain(outR, res.out); });
    std::thread terr([&] { drain(errR, res.err); });
    std::thread tin([&] {
        std::size_t off = 0;
        while (off < input.size()) {
            DWORD n = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(input.size() - off, 1u << 30));
            if (!::WriteFile(inW, input.data() + off, chunk, &n, nullptr) || n == 0) break;
            off += n;
        }
        ::CloseHandle(inW);  // EOF for the child's stdin
    });

    // The wait functions take at most INFINITE - 1 ms: a limit beyond 49 days is cut to that.
    auto waitMs = [&] { return deadline.remainingMs<DWORD>(INFINITE - 1, INFINITE); };
    bool timedOut = ::WaitForSingleObject(pi.hProcess, waitMs()) == WAIT_TIMEOUT;
    if (!timedOut) {
        std::unique_lock<std::mutex> lock(doneMutex);
        auto drained = [&] { return draining == 0; };
        const DWORD left = waitMs();
        if (left == INFINITE) doneCv.wait(lock, drained);
        else timedOut = !doneCv.wait_for(lock, std::chrono::milliseconds(left), drained);
    }
    if (timedOut) {
        if (job) ::TerminateJobObject(job, 1);   // kills the whole tree, which closes the pipes
        ::TerminateProcess(pi.hProcess, 1);
        ::WaitForSingleObject(pi.hProcess, INFINITE);
    }
    tin.join(); tout.join(); terr.join();
    res.truncated = trunc.load();

    DWORD code = 0;
    ::GetExitCodeProcess(pi.hProcess, &code);
    ::CloseHandle(outR); ::CloseHandle(errR);
    if (job) ::CloseHandle(job);
    ::CloseHandle(pi.hProcess); ::CloseHandle(pi.hThread);
    if (timedOut) throw ProcError("process timed out");
    res.code = static_cast<int>(code);
    return res;
}

#else  // ---------------------------------------------------------------------- POSIX

// Writing to a pipe whose read end the child has closed raises SIGPIPE by default, which would kill
// the whole interpreter; ignore it process-wide (once) so the write just returns EPIPE instead.
inline void ensureSigpipeIgnored() {
    static const bool once = [] { ::signal(SIGPIPE, SIG_IGN); return true; }();
    (void)once;
}

// Owns one file descriptor.
class Fd {
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    Fd(Fd&& o) noexcept : fd_(std::exchange(o.fd_, -1)) {}
    Fd& operator=(Fd&& o) noexcept {
        if (this != &o) { reset(); fd_ = std::exchange(o.fd_, -1); }
        return *this;
    }
    ~Fd() { reset(); }
    void reset() { if (fd_ >= 0) ::close(std::exchange(fd_, -1)); }
    int get() const { return fd_; }
    bool open() const { return fd_ >= 0; }

private:
    int fd_;
};

// Both ends are close-on-exec and above the standard descriptors, which the child replaces by dup2 (with
// its own stdin closed, a process would otherwise get a pipe numbered 0).
struct Pipe {
    Fd read, write;
    Pipe() {
        int ends[2];
        if (::pipe(ends) != 0) fail();
        Fd r(ends[0]), w(ends[1]);
        read = Fd(::fcntl(r.get(), F_DUPFD_CLOEXEC, 3));
        write = Fd(::fcntl(w.get(), F_DUPFD_CLOEXEC, 3));
        if (!read.open() || !write.open()) fail();
    }

private:
    [[noreturn]] static void fail() { throw ProcError(std::string("pipe failed: ") + std::strerror(errno)); }
};

// Mark every descriptor but the standard ones close-on-exec: open files, sockets, and the pipes of children
// that other workers are starting are not the new program's business. Only async-signal-safe calls.
inline void closeOthersOnExec() {
#if defined(__linux__) && defined(SYS_close_range)
    constexpr unsigned kCloseRangeCloexec = 1u << 2;
    if (::syscall(SYS_close_range, 3u, ~0u, kCloseRangeCloexec) == 0) return;   // Linux 5.11
#endif
    const long limit = ::sysconf(_SC_OPEN_MAX);
    const int end = limit > 0 && limit < INT_MAX ? static_cast<int>(limit) : 65536;
    for (int fd = 3; fd < end; ++fd) ::fcntl(fd, F_SETFD, FD_CLOEXEC);
}

// A started child, the leader of its own process group. If it was not waited for (a timeout, an
// exception), the whole group is killed, so that no grandchild goes on running or keeps a pipe open.
class ChildProcess {
public:
    explicit ChildProcess(pid_t pid) : pid_(pid) {}
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ~ChildProcess() {
        if (reaped_) return;
        ::kill(-pid_, SIGKILL);
        wait();
    }
    void wait() { while (!poll(0)) {} }
    // Whether the child has ended; `options` as for waitpid (WNOHANG: do not wait for it).
    bool poll(int options) {
        const pid_t got = reaped_ ? pid_ : ::waitpid(pid_, &status_, options);
        reaped_ = got == pid_ || (got < 0 && errno != EINTR);   // an error: there is nothing to wait for
        return reaped_;
    }
    int status() const { return status_; }

private:
    pid_t pid_;
    int status_ = 0;
    bool reaped_ = false;
};

// Read what is there; closes `fd` at the end of the stream. False if output was dropped at the cap.
inline bool drainSome(Fd& fd, std::string& out) {
    char buf[65536];
    const ssize_t n = ::read(fd.get(), buf, sizeof(buf));
    if (n > 0) return capture(out, buf, static_cast<std::size_t>(n));
    if (n == 0 || (errno != EINTR && errno != EAGAIN)) fd.reset();
    return true;
}
// Write what fits; closes `fd` (the child's end of input) when all is written or the child stopped reading.
inline void feedSome(Fd& fd, const std::string& input, std::size_t& offset) {
    const ssize_t n = ::write(fd.get(), input.data() + offset, input.size() - offset);
    if (n > 0) offset += static_cast<std::size_t>(n);
    if (offset == input.size() || (n < 0 && errno != EINTR && errno != EAGAIN)) fd.reset();
}

inline Invocation programInvocation(const std::vector<std::string>& argv) {
    if (argv.empty()) throw ProcError("empty argument list");
    return Invocation{argv[0], argv};
}
inline Invocation shellInvocation(const std::string& command) {
    return Invocation{"/bin/sh", {"/bin/sh", "-c", command}};
}

inline ProcResult run(const Invocation& invocation, const std::string& cwd,
                      const std::string& input, double timeoutSecs) {
    const std::vector<std::string>& argv = invocation.argv;
    ensureSigpipeIgnored();

    Pipe in, out, err, startError;
    // startError carries a stage tag + errno so the parent can tell a chdir(cwd) failure apart from an
    // execvp failure. One write() of this POD is atomic (< PIPE_BUF).
    struct StartError { char stage; int err; };   // stage: 'c' = chdir, 'x' = exec

    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto& s : argv) cargv.push_back(const_cast<char*>(s.c_str()));
    cargv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0) throw ProcError(std::string("fork failed: ") + std::strerror(errno));
    if (pid == 0) {
        // CHILD: only async-signal-safe calls before exec.
        auto fail = [&](char stage) {
            const StartError e{stage, errno};
            const ssize_t w = ::write(startError.write.get(), &e, sizeof(e));
            (void)w;
            ::_exit(127);
        };
        // Lead a process group of its own, so that the whole tree can be killed (kill(-pid)).
        ::setpgid(0, 0);
        ::signal(SIGPIPE, SIG_DFL);   // an ignored signal stays ignored across exec, and `yes | head` would not end
        ::dup2(in.read.get(), 0); ::dup2(out.write.get(), 1); ::dup2(err.write.get(), 2);
        closeOthersOnExec();
        if (!cwd.empty() && ::chdir(cwd.c_str()) != 0) fail('c');
        ::execvp(cargv[0], cargv.data());
        fail('x');
    }

    ChildProcess child(pid);
    in.read.reset(); out.write.reset(); err.write.reset(); startError.write.reset();

    // Blocks until the child either execs (close-on-exec ends the stream) or reports why it could not.
    StartError e{'x', 0};
    ssize_t got;
    do got = ::read(startError.read.get(), &e, sizeof(e)); while (got < 0 && errno == EINTR);
    startError.read.reset();
    if (got == static_cast<ssize_t>(sizeof(e))) {
        child.wait();
        if (e.stage == 'c')
            throw ProcError("failed to change directory to '" + cwd + "': " + std::strerror(e.err));
        throw ProcError("failed to start '" + invocation.program + "': " + std::strerror(e.err));
    }

    const Deadline deadline(timeoutSecs);
    auto requireTime = [&] { if (deadline.passed()) throw ProcError("process timed out"); };
    ProcResult res;
    std::size_t fed = 0;
    if (input.empty()) in.write.reset();
    else ::fcntl(in.write.get(), F_SETFL, O_NONBLOCK);
    while (in.write.open() || out.read.open() || err.read.open()) {
        requireTime();
        // poll skips the negative descriptors of closed streams.
        std::array<pollfd, 3> fds{{{in.write.get(), POLLOUT, 0}, {out.read.get(), POLLIN, 0}, {err.read.get(), POLLIN, 0}}};
        const int ready = ::poll(fds.data(), fds.size(), deadline.remainingMs<int>(INT_MAX, -1));
        if (ready < 0 && errno != EINTR) throw ProcError(std::string("poll failed: ") + std::strerror(errno));
        if (ready <= 0) continue;
        if (fds[0].revents) feedSome(in.write, input, fed);
        if (fds[1].revents && !drainSome(out.read, res.out)) res.truncated = true;
        if (fds[2].revents && !drainSome(err.read, res.err)) res.truncated = true;
    }
    if (!(timeoutSecs > 0)) child.wait();
    while (!child.poll(WNOHANG)) {   // its output is closed, so it normally ends at once
        requireTime();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    const int status = child.status();
    if (WIFEXITED(status)) res.code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) res.code = 128 + WTERMSIG(status);  // conventional 128+signal
    else res.code = -1;
    return res;
}

#endif

}  // namespace kirito::proccompat

#endif
