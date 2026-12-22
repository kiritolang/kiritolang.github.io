// The dispatcher's task surface for an embedder (Section 17 of the C++ reference): spawnTask, taskDone, joinTask,
// forgetTask, packArgs/unpackArgs and findFunctionBySpan, called directly; and the range checks of
// createSemaphore/createBarrier, which C++ can pass values the Kirito constructors never forward. C++ because these are the C++ functions
// themselves: Kirito reaches them only through `parallel`, whose goldens (parallel_*.ki) cover that path, and a
// forgotten task's record is visible only to joinTask.
// Each dispatcher is made with std::nullopt, the default's seed: g++ 13 at -O1 takes a default-constructed one's
// std::optional seed for uninitialized (a false positive) and -Werror stops the build.

#include <chrono>
#include <cstdint>
#include <limits>
#include <string>
#include <thread>
#include <vector>

#include "../parallel_util.hpp"

using namespace kitest;
using namespace kirito;

namespace {

constexpr const char* kSource =
    "var double = Function(x, k = 2):\n"
    "    return x * k\n"
    "var fail = Function():\n"
    "    throw \"boom\"\n";

struct Spawnable {
    std::string file;
    uint32_t line = 0, col = 0;
    std::string source;
};

// The function `name` of the program at `path`, as spawnTask wants it.
Spawnable spawnable(KiritoVM& vm, const std::string& path, const std::string& name) {
    RootScope rs(vm);
    Handle fn = rs.add(vm.runSource(std::string(kSource) + name + "\n", path));
    const auto& kf = static_cast<const KiFunction&>(vm.arena().deref(fn));
    return {path, kf.def().span.line, kf.def().span.col, kf.def().source};
}

std::string argsBlob(KiritoVM& vm, std::vector<Handle> positional, std::vector<NamedArg> named = {}) {
    return packArgs(vm, positional, named);
}

uint64_t spawn(KiritoDispatcher& d, const Spawnable& s, std::string blob) {
    return d.spawnTask(s.file, s.line, s.col, std::move(blob), {}, s.source);
}

void awaitDone(KiritoDispatcher& d, uint64_t id) {
    while (!d.taskDone(id)) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

bool joinable(KiritoDispatcher& d, uint64_t id) {
    bool hasError = false;
    std::string text;
    try {
        d.joinTask(id, hasError, text);
        return true;
    } catch (const KiritoError& e) {
        CHECK(std::string(e.what()).find("parallel: invalid task handle") != std::string::npos);
        return false;
    }
}

}  // namespace

int main() {
    const std::string path = writeTempKi(kSource);

    noDeadlock("spawnTask + joinTask: result, keyword argument, worker error", 60.0, [&] {
        KiritoDispatcher d(std::nullopt);
        KiritoVM& vm = d.mainVM();
        Spawnable dbl = spawnable(vm, path, "double");
        Spawnable fail = spawnable(vm, path, "fail");

        uint64_t a = spawn(d, dbl, argsBlob(vm, {vm.makeInt(21)}));
        uint64_t b = spawn(d, dbl, argsBlob(vm, {vm.makeInt(5)}, {NamedArg{"k", vm.makeInt(7)}}));
        uint64_t c = spawn(d, fail, argsBlob(vm, {}));
        bool hasError = true;
        std::string text;
        CHECK(vm.stringify(dumpfmt::read(vm, d.joinTask(a, hasError, text))) == "42");
        CHECK(!hasError);
        CHECK(vm.stringify(dumpfmt::read(vm, d.joinTask(b, hasError, text))) == "35");
        CHECK(!hasError);
        d.joinTask(c, hasError, text);
        CHECK(hasError);
        CHECK(text.find("boom") != std::string::npos);
        // joinTask may be called once: the record is gone, and taskDone calls an unknown id finished.
        CHECK(!joinable(d, a));
        CHECK(d.taskDone(a));
        CHECK(d.taskDone(0));
        CHECK(!joinable(d, 0));
    });

    noDeadlock("forgetTask of an unknown or joined id does nothing", 60.0, [&] {
        KiritoDispatcher d(std::nullopt);
        KiritoVM& vm = d.mainVM();
        Spawnable dbl = spawnable(vm, path, "double");
        d.forgetTask(0);
        d.forgetTask(12345);
        uint64_t a = spawn(d, dbl, argsBlob(vm, {vm.makeInt(1)}));
        bool hasError = false;
        std::string text;
        d.joinTask(a, hasError, text);
        d.forgetTask(a);
        d.forgetTask(a);
        CHECK(!joinable(d, a));
    });

    noDeadlock("forgetTask of a task already reaped drops it at once", 60.0, [&] {
        KiritoDispatcher d(std::nullopt);
        KiritoVM& vm = d.mainVM();
        Spawnable dbl = spawnable(vm, path, "double");
        uint64_t a = spawn(d, dbl, argsBlob(vm, {vm.makeInt(1)}));
        awaitDone(d, a);
        // The next spawn joins the threads of finished tasks; give `a` time to get on that list.
        uint64_t b = 0;
        for (int i = 0; i < 200; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            b = spawn(d, dbl, argsBlob(vm, {vm.makeInt(2)}));
            bool hasError = false;
            std::string text;
            d.joinTask(b, hasError, text);
        }
        d.forgetTask(a);
        CHECK(!joinable(d, a));
    });

    noDeadlock("forgetTask of a running task drops it once its thread is joined", 60.0, [&] {
        KiritoDispatcher d(std::nullopt);
        KiritoVM& vm = d.mainVM();
        Spawnable dbl = spawnable(vm, path, "double");
        uint64_t a = spawn(d, dbl, argsBlob(vm, {vm.makeInt(3)}));
        d.forgetTask(a);    // most likely still running; at the latest, done but not yet joined
        awaitDone(d, a);
        bool gone = false;
        for (int i = 0; i < 400 && !gone; ++i) {   // each spawn joins the finished threads and drops forgotten ones
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            uint64_t b = spawn(d, dbl, argsBlob(vm, {vm.makeInt(4)}));
            gone = !joinable(d, a);
            bool hasError = false;
            std::string text;
            d.joinTask(b, hasError, text);
        }
        CHECK(gone);
    });

    noDeadlock("a dispatcher destroyed with unjoined Task values in its main VM", 60.0, [&] {
        // ~KiritoDispatcher destroys the main VM before its own members, since each Task value it frees calls
        // forgetTask. One worker is still blocked when shutdown aborts it, one has finished.
        KiritoDispatcher d(std::nullopt);
        KiritoVM& vm = d.mainVM();
        RootScope rs(vm);
        const std::string defs = "var parallel = import(\"parallel\")\n"
                                 "var waiter = Function(q): return q.get()\n"
                                 "var double = Function(x): return x * 2\n";
        // The file holds only the definitions: a worker loads it again, and a spawn at its top level would throw.
        const std::string file = writeTempKi(defs);
        Handle tasks = rs.add(vm.runSource(defs +
                                           "var done = parallel.spawn(double, 4)\n"
                                           "while not done.done():\n"
                                           "    pass\n"
                                           "[done, parallel.spawn(waiter, parallel.Queue())]\n",
                                           file));
        vm.registerGlobal("keep", tasks);
        d.shutdown();
        std::error_code ec;
        std::filesystem::remove(file, ec);
    });

    noDeadlock("packArgs / unpackArgs round trip, and a corrupt blob", 60.0, [&] {
        KiritoDispatcher d(std::nullopt);
        KiritoVM& vm = d.mainVM();
        RootScope rs(vm);
        Handle s = rs.add(vm.makeString("text"));
        std::string blob = argsBlob(vm, {vm.makeInt(1), s}, {NamedArg{"name", vm.makeInt(2)}});
        Handle packed = rs.add(dumpfmt::read(vm, blob));
        std::vector<Handle> pos;
        std::vector<NamedArg> named;
        unpackArgs(vm, packed, pos, named);
        CHECK(pos.size() == 2 && vm.stringify(pos[0]) == "1" && vm.stringify(pos[1]) == "text");
        CHECK(named.size() == 1 && named[0].name == "name" && vm.stringify(named[0].value) == "2");
        for (const char* bad : {"5", "[1]", "[1, 2, 3]", "[{}, []]", "[[], []]"}) {
            Handle h = rs.add(vm.runSource(std::string(bad) + "\n"));
            std::vector<Handle> p2;
            std::vector<NamedArg> n2;
            CHECK_THROWS_MSG(unpackArgs(vm, h, p2, n2), "parallel: corrupt spawn arguments");
        }
    });

    noDeadlock("findFunctionBySpan: position and nesting depth", 60.0, [&] {
        Parser parser(Lexer("var f = Function(x):\n"
                            "    var g = Function(y): return y\n"
                            "    return g\n"
                            "class C:\n"
                            "    var m = Function(self): return 1\n").tokenize());
        ast::Program prog = parser.parseProgram();
        int depth = -1;
        const ast::FunctionExpr* f = findFunctionBySpan(prog, 1, 9, depth);
        CHECK(f != nullptr && depth == 0);
        const ast::FunctionExpr* g = findFunctionBySpan(prog, 2, 13, depth);
        CHECK(g != nullptr && g != f && depth == 1);
        const ast::FunctionExpr* m = findFunctionBySpan(prog, 5, 13, depth);
        CHECK(m != nullptr && depth == 1);
        CHECK(findFunctionBySpan(prog, 1, 1, depth) == nullptr);
        CHECK(depth == 0);
    });

    noDeadlock("createSemaphore / createBarrier reject what the Kirito constructors reject", 60.0, [] {
        KiritoDispatcher d(std::nullopt);
        CHECK_THROWS_MSG(d.createSemaphore(-1), "parallel.Semaphore: value must be >= 0");
        CHECK_THROWS_MSG(d.createSemaphore(INT64_MIN), "parallel.Semaphore: value must be >= 0");
        CHECK_THROWS_MSG(d.createBarrier(0), "parallel.Barrier: parties must be >= 1");
        CHECK_THROWS_MSG(d.createBarrier(-7), "parallel.Barrier: parties must be >= 1");
        CHECK_THROWS_MSG(d.createBarrier(INT64_MIN), "parallel.Barrier: parties must be >= 1");
        CHECK_THROWS_MSG(Semaphore(1, -1), "parallel.Semaphore: value must be >= 0");
        CHECK_THROWS_MSG(Barrier(1, 0), "parallel.Barrier: parties must be >= 1");
        // The boundaries are accepted: no permit (acquire without blocking fails), and a barrier of one party.
        auto sem = d.createSemaphore(0);
        CHECK(sem->acquire(false, std::nullopt) == WaitResult::TimedOut);
        CHECK(sem->release());
        CHECK(sem->acquire(false, std::nullopt) == WaitResult::Ok);
        auto bar = d.createBarrier(1);
        CHECK(bar->parties() == 1);
        int64_t index = -1;
        CHECK(bar->wait(std::nullopt, index) == WaitResult::Ok && index == 0);
        CHECK(d.createBarrier(INT64_MAX)->parties() == INT64_MAX);
        // A rejected one leaves the dispatcher usable, and shutdown still finds every primitive.
        auto q = d.createQueue(0);
        d.shutdown();
        std::string out;
        CHECK(q->get(true, std::nullopt, out) == WaitResult::Aborted);
    });

    // A C++ caller can pass any double as a timeout; the Kirito `parallel` module refuses NaN and negatives first, so
    // only C++ reaches these. Before, NaN and -inf went on to wait_for, whose conversion to nanoseconds is undefined.
    noDeadlock("a NaN or negative timeout from C++ is refused by every primitive; +inf waits like none", 60.0, [] {
        KiritoDispatcher d(std::nullopt);
        const char* msg = "parallel: timeout must be >= 0 (use None to wait forever)";
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        auto q = d.createQueue(1);
        auto lock = d.createLock();
        auto ev = d.createEvent();
        auto sem = d.createSemaphore(0);
        auto bar = d.createBarrier(2);
        std::string out;
        int64_t index = -1;
        for (double bad : {nan, -inf, -1.0, -1e-300}) {
            CHECK_THROWS_MSG(q->put("x", true, bad), msg);
            CHECK_THROWS_MSG(q->get(true, bad, out), msg);
            CHECK_THROWS_MSG(lock->acquire(true, bad), msg);
            CHECK_THROWS_MSG(ev->wait(bad), msg);
            CHECK_THROWS_MSG(sem->acquire(true, bad), msg);
            CHECK_THROWS_MSG(bar->wait(bad, index), msg);
        }
        // Nothing changed: the queue is empty, the lock free, no party waits at the barrier.
        CHECK(q->size() == 0 && !lock->locked() && bar->nwaiting() == 0);
        CHECK(q->get(true, 0.0, out) == WaitResult::TimedOut);   // 0 and -0.0 poll
        CHECK(sem->acquire(true, -0.0) == WaitResult::TimedOut);
        ev->set();
        CHECK(ev->wait(inf) == WaitResult::Ok);                   // +inf: no limit
        CHECK(q->put("y", true, inf) == WaitResult::Ok);
        CHECK(q->get(true, inf, out) == WaitResult::Ok && out == "y");
    });

    std::error_code ec;
    std::filesystem::remove(path, ec);
    return RUN_TESTS();
}
