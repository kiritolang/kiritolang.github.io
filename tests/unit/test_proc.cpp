// Direct C++ unit tests for the cross-platform process layer (proc_compat.hpp) backing
// sys.createprocess / sys.shell. These drive proccompat::run() straight (no VM), so the
// fork/exec/pipe/poll machinery (threads on Windows) is exercised on its own — and, crucially, under
// asan/tsan. The substantive cases use POSIX shell commands (the sanitizer matrix is Linux); Windows gets a
// portable smoke set.
#include <chrono>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito/proc_compat.hpp"

using namespace kirito::proccompat;

#if !defined(_WIN32)
static Invocation sh(const std::string& c) { return shellInvocation(c); }
#endif

int main() {
    // Spawn failures are catchable ProcErrors on every platform (no crash).
    CHECK_THROWS_MSG(run(programInvocation({}), "", "", 0.0), "empty argument list");                              // empty argv
    CHECK_THROWS_MSG(run(programInvocation({"no_such_program_zzz_kirito_xyz"}), "", "", 0.0), "no_such_program_zzz_kirito_xyz");  // not found

#if !defined(_WIN32)
    // --- exit codes ---
    CHECK(run(sh("exit 0"), "", "", 0.0).code == 0);
    CHECK(run(sh("exit 7"), "", "", 0.0).code == 7);
    CHECK(run(sh("exit 255"), "", "", 0.0).code == 255);

    // --- stdout / stderr captured on the right (separate) streams ---
    {
        ProcResult r = run(sh("printf out; printf err 1>&2"), "", "", 0.0);
        CHECK(r.out == "out");
        CHECK(r.err == "err");
        CHECK(r.code == 0);
    }

    // --- stdin is delivered, including embedded NUL bytes (length-based, byte-faithful) ---
    {
        std::string in("a\0b\0\0c", 6);
        ProcResult r = run(programInvocation({"/bin/cat"}), "", in, 0.0);
        CHECK(r.out.size() == 6);
        CHECK(r.out == in);
    }

    // --- THE DEADLOCK CASE: ~1 MB on stdin AND stdout AND stderr at once. A single-threaded
    //     drain, one stream after the other, would wedge here; served together, the sizes are exact. ---
    {
        std::string big(1000000, 'Z');
        ProcResult r = run(sh("cat >/dev/null; head -c 1000000 /dev/zero; head -c 1000000 /dev/zero 1>&2"),
                           "", big, 0.0);
        CHECK(r.code == 0);
        CHECK(r.out.size() == 1000000);
        CHECK(r.err.size() == 1000000);
    }

    // --- a child that never reads a big stdin must not wedge the writer (EPIPE handled) ---
    {
        std::string big(1000000, 'Y');
        ProcResult r = run(sh("printf done"), "", big, 0.0);  // ignores stdin, exits
        CHECK(r.out == "done");
        CHECK(r.code == 0);
    }

    // --- cwd changes the child's working directory ---
    {
        ProcResult def = run(sh("pwd"), "", "", 0.0);
        ProcResult set = run(sh("pwd"), "/tmp", "", 0.0);
        CHECK(!set.out.empty());
        CHECK(set.out != def.out);
        CHECK(set.out.find("tmp") != std::string::npos);
    }

    // --- a nonexistent cwd fails to start (chdir in the child) -> ProcError ---
    CHECK_THROWS_MSG(run(sh("pwd"), "/no/such/dir/zzz_kirito", "", 0.0),
                     "failed to change directory to '/no/such/dir/zzz_kirito': ");

    // --- timeout kills the child and throws; a fast child under a generous timeout does not ---
    CHECK(run(sh("sleep 0.05"), "", "", 5.0).code == 0);
    CHECK_THROWS_MSG(run(sh("sleep 5"), "", "", 0.3), "process timed out");

    // --- timeout kills the WHOLE process group: a backgrounded grandchild that outlives its parent
    //     shell must not keep the pipes open and hang the run. `sleep 30 & wait` keeps sh
    //     alive to the timeout; without the group kill the surviving sleep would hold stdout and this
    //     would block ~30s. Assert it both throws AND returns promptly. ---
    {
        auto t0 = std::chrono::steady_clock::now();
        CHECK_THROWS_MSG(run(sh("sleep 30 & wait"), "", "", 0.4), "process timed out");
        double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(secs < 10.0);  // ~0.4s in practice; a regression would wedge until the grandchild exits
    }

    // --- a child killed by a signal reports 128 + signal (here SIGKILL = 9 -> 137) ---
    CHECK(run(sh("kill -9 $$"), "", "", 0.0).code == 137);

    // --- empty output and no-trailing-newline output are preserved exactly ---
    CHECK(run(sh("true"), "", "", 0.0).out.empty());
    CHECK(run(sh("printf abc"), "", "", 0.0).out == "abc");

    // --- resource hygiene: 200 spawns must not leak fds (>1024) or zombies ---
    {
        int okCount = 0;
        for (int i = 0; i < 200; ++i)
            if (run(sh("exit 0"), "", "", 0.0).code == 0) ++okCount;
        CHECK(okCount == 200);
    }
#else
    // Windows portable smoke (the rich cases above run on the Linux sanitizer matrix).
    CHECK(run(programInvocation({"cmd.exe", "/c", "exit 0"}), "", "", 0.0).code == 0);
    CHECK(run(programInvocation({"cmd.exe", "/c", "exit 7"}), "", "", 0.0).code == 7);
    {
        ProcResult r = run(programInvocation({"cmd.exe", "/c", "echo hi"}), "", "", 0.0);
        CHECK(r.code == 0);
        CHECK(r.out.find("hi") != std::string::npos);
    }
    CHECK_THROWS_MSG(run(programInvocation({"cmd.exe", "/c", "ping -n 10 127.0.0.1 >NUL"}), "", "", 0.3), "process timed out");  // timeout
    {   // cmd.exe takes the shell command as written, quotes included (an argv-quoted one arrived as \")
        ProcResult r = run(shellInvocation("\"cmd.exe\" /c \"echo quoted\""), "", "", 0.0);
        CHECK(r.code == 0);
        CHECK(r.out.find("quoted") != std::string::npos);
    }
#endif

    return RUN_TESTS();
}
