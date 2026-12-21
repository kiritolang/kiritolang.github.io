// C++ only: overloads of the Value API, lazy iteration, root scopes, stack limits, task arguments and timeouts of
// the parallel primitives have no Kirito surface of their own. Nor do the embedder's duties and contracts below:
// the write barrier of a native type, AuxRoots, PinnedHandle and VM lifetimes, install<T>() twice, a missing
// deserializer, KiritoError::traceback, the settings a dispatcher hands its workers, and `parallel` installed in
// a VM without a dispatcher (`ki` always has one). Nor do Args' bounds and the base iterate() contract.

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "../parallel_util.hpp"

using namespace kirito;

namespace {

std::string errorOf(const std::function<void()>& fn) {
    try { fn(); } catch (const KiritoError& e) { return e.what(); }
    return "";
}

// Yields 1.5, 2.5, ... : fresh boxes, so an element that nobody roots is collected.
struct Halves : NativeClass<Halves> {
    static constexpr const char* kTypeName = "Halves";
    int count;
    int* pulls;
    Halves(int n, int* p) : count(n), pulls(p) {}
    struct Iter : LazyIterator {
        int left, i = 0;
        int* pulls;
        Iter(int n, int* p) : left(n), pulls(p) {}
        std::optional<Handle> next(KiritoVM& vm) override {
            if (i == left) return std::nullopt;
            ++*pulls;
            return vm.makeFloat(++i + 0.5);
        }
    };
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        return std::make_unique<Iter>(count, pulls);
    }
};

void wrappersAreValues() {
    KiritoVM vm;
    Integer i(vm, 5);
    Float f(vm, 1.5);
    String s(vm, "x");
    Bool b(vm, true);
    List xs(vm);
    xs.push(i).push(f).push(s).push(b).push(List(vm, {1}));
    CHECK(xs.str() == "[5, 1.5, 'x', True, [1]]");
    Set st(vm);
    st.add(i).add(f).add(s).add(b);
    CHECK(st.contains(i) && st.contains(f) && st.contains(s) && st.contains(b) && !st.contains(Integer(vm, 6)));
    Dict d(vm);
    d.set("i", i).set("f", f).set("s", s).set(s, i);
    CHECK(d.size() == 4 && d["i"].asInt() == 5 && d[s].asInt() == 5);
    CHECK(i.compare(5) && !i.compare(6L) && i.compare(5.0) && i.compare(Integer(vm, 5)));
    CHECK(f.compare(1.5) && Float(vm, 2.0).compare(2) && Float(vm, 2.0).compare(2u));
}

// C++ API, no Kirito surface: an unsigned C++ value above 2**63-1 has no Integer, so the constructors throw
// the Integer-overflow error instead of bit-casting it to a negative number.
void unsignedAboveTheIntegerRangeThrows() {
    KiritoVM vm;
    const std::string outOfRange = " is out of the Integer range (use int.BigInt for exact, bits for wrapping arithmetic)";
    const unsigned long long largest = 9223372036854775807ULL;
    CHECK(Value(vm, largest).asInt() == std::numeric_limits<int64_t>::max());
    CHECK(Integer(vm, largest).value() == std::numeric_limits<int64_t>::max());
    CHECK(Integer(vm, 4294967295u).value() == 4294967295LL);
    CHECK(errorOf([&] { (void)Value(vm, largest + 1); }) == "integer overflow: 9223372036854775808" + outOfRange);
    CHECK(errorOf([&] { (void)Integer(vm, largest + 1); }) == "integer overflow: 9223372036854775808" + outOfRange);
    CHECK(errorOf([&] { (void)Integer(vm, std::numeric_limits<unsigned long long>::max()); }) ==
          "integer overflow: 18446744073709551615" + outOfRange);
}

void listContainsSurvivesAnEqThatClearsTheList() {
    KiritoVM vm;
    PinnedHandle pair(vm, vm.runSource("var xs = []\n"
                                       "class E:\n"
                                       "    var _eq_ = Function(self, o):\n"
                                       "        xs.clear()\n"
                                       "        return False\n"
                                       "for i in range(20):\n"
                                       "    xs.append(E())\n"
                                       "[xs, E()]\n"));
    List both = pair.value().asList();
    CHECK(!both[0].asList().contains(both[1]));
    CHECK(both[0].len() == 0);
}

// `equals`, `==` and Kirito's `==` are one predicate.
void equalsIsTheEqualityOfTheLanguage() {
    KiritoVM vm;
    PinnedHandle made(vm, vm.runSource("class P:\n"
                                       "    var _init_ = Function(self, n): self.n = n\n"
                                       "    var _eq_ = Function(self, o): return self.n == o.n\n"
                                       "var m = import(\"math\")\n"
                                       "var c = import(\"complex\")\n"
                                       "[[P(1)], [P(1)], [P(2)], {\"k\": P(1)}, {\"k\": P(1)}, 2, c.Complex(2, 0), m.nan]\n"));
    const List v = made.value().asList();
    const std::vector<std::tuple<int, int, bool>> cases{{0, 1, true}, {0, 2, false}, {3, 4, true}, {5, 6, true},
                                                        {6, 5, true}, {7, 7, false}, {0, 5, false}};
    for (const auto& [i, j, same] : cases) {
        CHECK(v[i].equals(v[j]) == same);
        CHECK((v[i] == v[j]) == same);
    }
}

void lazyIteration() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    int pulls = 0;
    PinnedHandle halves(vm, vm.alloc(std::make_unique<Halves>(5, &pulls)));
    double sum = 0;
    streamIterate(vm, halves, "unused", [&](Handle h) {
        (void)vm.makeString("pressure");
        sum += Value(vm, h).asFloat();
        return sum < 4;                 // 1.5 + 2.5: stop, and pull no further element
    });
    CHECK(sum == 4 && pulls == 2);
    auto it = vm.arena().deref(halves).lazyIterate(vm, halves);
    CHECK(it != nullptr);
    RootScope rs(vm);
    const auto first = it->next(vm);
    CHECK(first && Value(vm, rs.add(*first)).asFloat() == 1.5);
    CHECK(errorOf([&] { streamIterate(vm, vm.makeInt(1), "fold expects an iterable", [](Handle) { return true; }); }) ==
          "fold expects an iterable, got 'Integer'");
    vm.registerGlobal("halves", halves);
    CHECK(vm.stringify(vm.runSource("var xs = []\nfor x in halves:\n    xs.append(x)\nxs\n")) ==
          "[1.5, 2.5, 3.5, 4.5, 5.5]");
}

void addAllRootsEveryHandle() {
    KiritoVM vm;
    vm.setGcEnabled(false);
    std::vector<Handle> fresh;
    for (int i = 0; i < 100; ++i) fresh.push_back(vm.makeInt(100000 + i));
    vm.setGcEnabled(true);
    vm.setGcThreshold(1);
    RootScope rs(vm);
    rs.addAll(fresh);
    for (int i = 0; i < 1000; ++i) (void)vm.makeInt(500000 + i);
    for (int i = 0; i < 100; ++i) CHECK(Value(vm, fresh[static_cast<std::size_t>(i)]).asInt() == 100000 + i);
}

void maxStackBytesStopsRecursion() {
    KiritoVM vm;
    const std::string depth = "var d = [0]\n"
                              "var rec = Function():\n"
                              "    d[0] = d[0] + 1\n"
                              "    rec()\n"
                              "try:\n"
                              "    rec()\n"
                              "catch as e:\n"
                              "    d.append(e)\n"
                              "d\n";
    vm.setMaxStackBytes(128 * 1024);
    const std::string shallow = vm.stringify(vm.runSource(depth));
    CHECK(shallow.find("maximum recursion depth exceeded") != std::string::npos);
    vm.setMaxStackBytes(512 * 1024);
    const std::string deeper = vm.stringify(vm.runSource(depth));
    CHECK(deeper.find("maximum recursion depth exceeded") != std::string::npos);
#if !defined(KIRITO_SANITIZER_BUILD)   // AddressSanitizer may move locals to the heap, where their distance says nothing
    CHECK(std::stoi(deeper.substr(1)) > std::stoi(shallow.substr(1)));
#endif
}

void taskArgumentsRoundTrip() {
    KiritoVM sender, receiver;
    sender.setGcThreshold(1);
    receiver.setGcThreshold(1);
    RootScope keep(sender);
    const Handle shared = keep.add(sender.runSource("[1.5, 'two']\n"));
    const std::vector<Handle> positional{shared, shared};
    const std::vector<NamedArg> keywords{{"key", shared}};
    const std::string blob = packArgs(sender, positional, keywords);

    RootScope rs(receiver);
    std::vector<Handle> pos;
    std::vector<NamedArg> named;
    const Handle packed = rs.add(dumpfmt::read(receiver, blob));
    unpackArgs(receiver, packed, pos, named);
    CHECK(pos.size() == 2 && pos[0] == pos[1]);
    CHECK(named.size() == 1 && named[0].name == "key" && named[0].value == pos[0]);
    CHECK(receiver.stringify(pos[0]) == "[1.5, 'two']");
    CHECK(errorOf([&] { unpackArgs(receiver, receiver.makeInt(1), pos, named); }) == "parallel: corrupt spawn arguments");
}

// Nothing but the call itself refers to the value, and its class allocates while it is written.
void aFreshValueIsRootedWhileItIsWritten() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    PinnedHandle cls(vm, vm.runSource("class P:\n"
                                      "    var _getstate_ = Function(self): return [[1.5], [2.5], [3.5]]\n"
                                      "    var _setstate_ = Function(self, s): self.s = s\n"
                                      "P\n"));
    const std::string blob = dumpfmt::write(vm, vm.arena().deref(cls).call(vm, {}));
    PinnedHandle back(vm, dumpfmt::read(vm, blob));
    CHECK(back.value().getAttr("s").str() == "[[1.5], [2.5], [3.5]]");
}

// Every primitive must keep waiting, however large the timeout, until the other thread acts.
void timeoutsBeyondTheClockWait() {
    for (const double limit : {1e9, 1e10, 9.3e9, 1e300, std::numeric_limits<double>::infinity()}) {
        KiritoDispatcher disp;
        auto queue = disp.createQueue(0);
        auto full = disp.createQueue(1);
        auto lock = disp.createLock();
        auto event = disp.createEvent();
        auto semaphore = disp.createSemaphore(0);
        auto barrier = disp.createBarrier(2);
        full->put("first", true, std::nullopt);
        std::atomic<bool> held{false};
        std::thread other([&] {
            lock->acquire(true, std::nullopt);
            held = true;
            const auto pause = [] { std::this_thread::sleep_for(std::chrono::milliseconds(5)); };
            std::string out;
            int64_t index = 0;
            pause(); queue->put("item", true, std::nullopt);
            pause(); full->get(true, std::nullopt, out);
            pause(); lock->release();
            pause(); event->set();
            pause(); semaphore->release();
            pause(); barrier->wait(std::nullopt, index);
        });
        while (!held) std::this_thread::yield();
        std::string out;
        int64_t index = 0;
        CHECK(queue->get(true, limit, out) == WaitResult::Ok);
        CHECK(full->put("second", true, limit) == WaitResult::Ok);
        CHECK(lock->acquire(true, limit) == WaitResult::Ok);
        CHECK(event->wait(limit) == WaitResult::Ok);
        CHECK(semaphore->acquire(true, limit) == WaitResult::Ok);
        CHECK(barrier->wait(limit, index) == WaitResult::Ok);
        other.join();
    }
}

// Both dispatchers are in one process: their references must not be interchangeable either.
void referencesDoNotCrossDispatchers() {
    KiritoDispatcher a, b;
    auto queue = a.createQueue(0);
    (void)b.createQueue(0);
    CHECK(a.queueById(queue->id()) == queue);
    CHECK(b.queueById(queue->id()) == nullptr);
    CHECK(queue->id() <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
}

// A native type holding one Handle, written as the C++ API page says: children() reports it, and a store into
// an object already in the arena goes through gcWriteBarrier. `barriered = false` is the mistake the barrier
// prevents, kept here to prove that the check below can fail.
struct Box : NativeClass<Box> {
    static constexpr const char* kTypeName = "Box";
    Handle value;
    void children(std::vector<Handle>& out) const override { out.push_back(value); }
    void store(KiritoVM& vm, Handle v, bool barriered) {
        if (barriered) gcWriteBarrier(vm.arena(), this, v);
        value = v;
    }
};

// An OLD native object gains a YOUNG value reachable only through it: a minor collection must keep the value,
// which only the barrier makes it look for.
void writeBarrierOfANativeTypeKeepsAYoungValue() {
    for (const bool barriered : {true, false}) {
        KiritoVM vm;
        vm.setGcEnabled(false);
        PinnedHandle box(vm, vm.alloc(std::make_unique<Box>()));
        vm.minorCollect();                                     // the box is promoted to the old generation
        auto& b = static_cast<Box&>(vm.arena().deref(box));
        b.store(vm, vm.makeString("young value"), barriered);   // its only reference is the box
        vm.minorCollect();
        if (barriered) CHECK(vm.stringify(b.value) == "young value");
        else CHECK_THROWS_MSG(vm.arena().deref(b.value), "dangling handle");
    }
}

// AuxRoots slots stay roots while nested RootScopes come and go, and stop being roots when the AuxRoots ends.
// popAuxRootsTo drops exactly the vectors registered after its mark.
void auxRootsOutliveNestedScopes() {
    KiritoVM vm;
    vm.setGcEnabled(false);
    Handle kept;
    {
        AuxRoots<2> roots(vm);
        {
            RootScope rs(vm);
            roots[0] = vm.makeString("kept by AuxRoots");
            rs.add(vm.makeString("kept by the RootScope only"));
        }
        vm.collectGarbage();
        CHECK(vm.stringify(roots[0]) == "kept by AuxRoots");
        kept = roots[0];
    }
    vm.collectGarbage();
    CHECK_THROWS_MSG(vm.arena().deref(kept), "dangling handle");

    std::vector<Handle> early{vm.makeString("early")}, late{vm.makeString("late")};
    vm.pushAuxRoots(&early);
    const std::size_t mark = vm.auxRootMark();
    vm.pushAuxRoots(&late);
    vm.popAuxRootsTo(mark);
    vm.collectGarbage();
    CHECK(vm.stringify(early[0]) == "early");
    CHECK_THROWS_MSG(vm.arena().deref(late[0]), "dangling handle");
    vm.popAuxRoots();
}

// "Destroy every PinnedHandle and every Value before the VM" (the C++ API page): a pinned one would unpin
// through a dead VM, so that case is a contract violation, not a test. What may outlive the VM is a
// PinnedHandle that no longer holds a pin: reset, or moved from.
void anEmptiedPinnedHandleOutlivesItsVM() {
    PinnedHandle wasReset, movedFrom;
    {
        KiritoVM vm;
        wasReset = PinnedHandle(vm, vm.makeString("a"));
        movedFrom = PinnedHandle(vm, vm.makeString("b"));
        PinnedHandle taker(std::move(movedFrom));
        CHECK(taker.pinned() && taker.value().str() == "b");
        wasReset.reset();
    }   // the VM and `taker` are gone; the two empty handles are destroyed later without touching the VM
    CHECK(!wasReset.pinned());
    CHECK(!movedFrom.pinned());
}

// Two module types under one name, for install<T>() twice.
struct FirstTwin : NativeModule {
    std::string name() const override { return "twin"; }
    void setup(ModuleBuilder& m) override { m.value("which", Value(m.vm(), "first")); }
};
struct SecondTwin : NativeModule {
    std::string name() const override { return "twin"; }
    void setup(ModuleBuilder& m) override { m.value("which", Value(m.vm(), "second")); }
};

// The same type installed twice works; a later install of the same name replaces the module until its first
// import, and after that the imported module is kept (modules are per-VM singletons).
void installTwice() {
    {
        KiritoVM vm;
        vm.install<FirstTwin>();
        vm.install<FirstTwin>();
        CHECK(vm.stringify(vm.runSource("import(\"twin\").which")) == "first");
    }
    {
        KiritoVM vm;
        vm.install<FirstTwin>();
        vm.install<SecondTwin>();
        const Handle module = vm.importModule("twin");
        CHECK(vm.stringify(vm.runSource("import(\"twin\").which")) == "second");
        vm.install<FirstTwin>();
        CHECK(vm.importModule("twin") == module);
        CHECK(vm.stringify(vm.runSource("import(\"twin\").which")) == "second");
    }
}

// A native type with _getstate_/_setstate_ that the loading VM never registered.
struct Tally : NativeClass<Tally> {
    static constexpr const char* kTypeName = "Tally";
    int64_t count = 0;
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "_getstate_")
            return makeMethod(vm, "_getstate_", {}, [self](KiritoVM& kv, std::span<const Handle>) -> Handle {
                return kv.makeInt(static_cast<Tally&>(kv.arena().deref(self)).count);
            }, std::vector<Handle>{self});
        if (name == "_setstate_")
            return makeMethod(vm, "_setstate_", {"state"}, [self](KiritoVM& kv, std::span<const Handle> a) -> Handle {
                static_cast<Tally&>(kv.arena().deref(self)).count = Value(kv, a[0]).asInt("Tally state");
                return kv.none();
            }, std::vector<Handle>{self});
        return Object::getAttr(vm, self, name);
    }
};

void aMissingDeserializerIsReported() {
    KiritoVM writer;
    auto tally = std::make_unique<Tally>();
    tally->count = 7;
    const std::string blob = dumpfmt::write(writer, writer.alloc(std::move(tally)));

    KiritoVM reader;   // registers no deserializer for Tally
    CHECK_THROWS_MSG(dumpfmt::read(reader, blob), "cannot deserialize 'Tally': no class or registered deserializer");
    CHECK(reader.stringify(reader.runSource("1 + 1")) == "2");   // the reader is still usable

    reader.registerDeserializer("Tally", [](KiritoVM& vm, Handle) { return vm.alloc(std::make_unique<Tally>()); });
    PinnedHandle back(reader, dumpfmt::read(reader, blob));
    CHECK(static_cast<Tally&>(reader.arena().deref(back)).count == 7);
}

// The frames an embedder gets in KiritoError::traceback, innermost first, and formatTraceback's rendering. The
// helpers have two statements each so that no call is inlined (an inlined call keeps its frame anyway).
void tracebackOfAKiritoError() {
    KiritoVM vm;
    try {
        vm.runSource("var inner = Function(x):\n"
                     "    var y = x\n"
                     "    return 1 // y\n"
                     "var outer = Function(x):\n"
                     "    var z = inner(x)\n"
                     "    return z\n"
                     "discard outer(0)\n",
                     "tb.ki");
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(std::string(e.what()) == "integer division by zero");
        CHECK(e.file == "tb.ki" && e.span.line == 3);
        CHECK(e.traceback.size() == 3);
        if (e.traceback.size() == 3) {
            CHECK(e.traceback[0].function == "inner" && e.traceback[0].line == 3 && e.traceback[0].file == "tb.ki");
            CHECK(e.traceback[1].function == "outer" && e.traceback[1].line == 5);
            CHECK(e.traceback[2].function == "<module>" && e.traceback[2].line == 7);
        }
        CHECK(formatTraceback(e.traceback) == "Traceback (most recent call last):\n"
                                              "  File \"tb.ki\", line 7, in <module>\n"
                                              "  File \"tb.ki\", line 5, in outer\n"
                                              "  File \"tb.ki\", line 3, in inner\n");
    }
}

// configureVM is how every worker VM is set up: it must carry the dispatcher's lib paths, call-depth limit, GC
// threshold and inlining switch.
void dispatcherSettingsReachWorkers() {
    const std::string probe = "var reach = Function(n):\n"
                              "    try:\n"
                              "        return reach(n + 1)\n"
                              "    catch as e:\n"
                              "        return n\n"
                              "var churn = Function():\n"
                              "    var xs = []\n"
                              "    for i in range(2000):\n"
                              "        xs.append([i])\n"
                              "    return len(xs)\n"
                              "discard churn()\n"
                              "reach(0)\n";
    KiritoDispatcher plain;
    KiritoDispatcher tuned;
    tuned.addLibPath("/kirito/test/lib");
    tuned.setMaxCallDepth(40);
    tuned.setGcThreshold(3);
    tuned.setInliningEnabled(false);
    KiritoVM ordinary, worker;
    plain.configureVM(ordinary);
    tuned.configureVM(worker);
    CHECK(worker.libPaths() == std::vector<std::string>{"/kirito/test/lib"});
    CHECK(!worker.inliningEnabled() && ordinary.inliningEnabled());
    const int64_t reachedTuned = Value(worker, worker.runSource(probe)).asInt("depth");
    const int64_t reachedPlain = Value(ordinary, ordinary.runSource(probe)).asInt("depth");
    CHECK(reachedTuned > 0 && reachedTuned < 40);
    CHECK(reachedPlain > 100);
    CHECK(worker.gcMajorCount() > ordinary.gcMajorCount());
}

// The same settings reach a worker that `parallel.spawn` really starts, so a spawn path that skipped configureVM fails
// here. The lib path, the depth limit and inlining are observable from Kirito in the worker; the GC threshold is not
// (no Kirito counter exists), so only the configureVM check above covers it. The plain dispatcher shows that each
// probe tells the two settings apart.
std::string settingsSeenBySpawnedWorker(bool tuned) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() /
                         ("ki_spawn_settings_" + std::to_string(std::random_device{}()) + (tuned ? "_tuned" : "_plain"));
    fs::create_directories(dir / "lib");
    std::ofstream(dir / "lib" / "settingslib.ki") << "var answer = 42\n";
    // Compiles only without inlining: the call makes the recursive InlineFunction an error while inlining is on.
    std::ofstream(dir / "lib" / "inliningprobe.ki") << "var again = InlineFunction(n): return again(n)\n"
                                                     "if False:\n"
                                                     "    discard again(1)\n";
    const std::string src = "var parallel = import(\"parallel\")\n"
                            "var reach = Function(n):\n"
                            "    try:\n"
                            "        return reach(n + 1)\n"
                            "    catch as e:\n"
                            "        return n\n"
                            "var settings = Function():\n"
                            "    var inlines = False\n"
                            "    try:\n"
                            "        discard import(\"inliningprobe\")\n"
                            "    catch as e:\n"
                            "        assert \"is recursive\" in String(e), String(e)\n"
                            "        inlines = True\n"
                            "    return [import(\"settingslib\").answer, reach(0) < 40, inlines]\n"
                            "var seen = None\n"
                            "if argmain:\n"
                            "    seen = parallel.spawn(settings).join()\n"
                            "seen\n";
    const std::string script = (dir / "main.ki").string();
    std::ofstream(script) << src;
    std::string seen;
    kitest::noDeadlock("settings reach a spawned worker", 60.0, [&] {
        KiritoDispatcher disp;
        disp.addLibPath((dir / "lib").string());
        if (tuned) {
            disp.setMaxCallDepth(40);
            disp.setInliningEnabled(false);
        }
        seen = disp.mainVM().stringify(disp.mainVM().runSource(src, script));
        disp.shutdown();
    });
    std::error_code ec;
    fs::remove_all(dir, ec);
    return seen;
}

void dispatcherSettingsReachSpawnedWorkers() {
    CHECK(settingsSeenBySpawnedWorker(true) == "[42, True, False]");
    CHECK(settingsSeenBySpawnedWorker(false) == "[42, False, True]");
}

// A bare VM has no `parallel` module. Installed by an embedder in a VM without a dispatcher, every constructor and
// spawn refuses with the documented error naming the call, never touching the missing dispatcher; cpucount needs
// none.
void parallelWithoutADispatcherRefuses() {
    {
        KiritoVM bare;   // without install<ParallelModule>() the module does not exist
        CHECK_THROWS_MSG(bare.runSource("import(\"parallel\")"), "no module named 'parallel'");
    }
    KiritoVM vm;
    vm.install<ParallelModule>();
    const char* calls[][2] = {
        {"parallel.Queue()", "parallel.Queue: requires running under a KiritoDispatcher"},
        {"parallel.Lock()", "parallel.Lock: requires running under a KiritoDispatcher"},
        {"parallel.Event()", "parallel.Event: requires running under a KiritoDispatcher"},
        {"parallel.Semaphore(2)", "parallel.Semaphore: requires running under a KiritoDispatcher"},
        {"parallel.Barrier(2)", "parallel.Barrier: requires running under a KiritoDispatcher"},
        {"parallel.spawn(Function(): return 1)", "parallel.spawn: requires running under a KiritoDispatcher"},
    };
    for (const auto& c : calls)
        CHECK_THROWS_MSG(vm.runSource(std::string("var parallel = import(\"parallel\")\n") + c[0]), c[1]);
    CHECK(Value(vm, vm.runSource("import(\"parallel\").cpucount()")).asInt("cpucount") >= 1);
    CHECK(Value(vm, vm.runSource("1 + 1")).asInt("sum") == 2);
}

// Args[i] past the arguments a native function was given throws, as at(i) does: it read stale VM stack slots, so
// slice.indices() without its length took whatever value lay there.
void argsIndexPastTheEndThrows() {
    KiritoVM vm;
    std::array<Handle, 1> one{vm.makeInt(7)};
    const Args a(vm, std::span<const Handle>(one), "demo");
    CHECK(a[0].asInt("first") == 7);
    CHECK(errorOf([&] { (void)a[1]; }) == "demo missing argument 2");
    CHECK(errorOf([&] { (void)a.at(1); }) == "demo missing argument 2");
    const Args noArgs(vm, std::span<const Handle>(), "empty");
    CHECK(errorOf([&] { (void)noArgs[0]; }) == "empty missing argument 1");
}

// A type without iteration gives nothing from iterate(), and each caller words the error with its own call and the
// type (sum(5) -> "sum() argument is not iterable, got 'Integer'", pinned by a .ki golden); the base used to throw a
// generic text, so those messages never appeared. Value::items() has no call to name, so it keeps the generic text.
void aTypeWithoutIterationGivesNothing() {
    KiritoVM vm;
    CHECK(!vm.arena().deref(vm.makeInt(5)).iterate(vm).has_value());
    CHECK(errorOf([&] { Value(vm, vm.makeInt(5)).items(); }) == "type 'Integer' is not iterable");
}

}  // namespace

int main() {
    wrappersAreValues();
    unsignedAboveTheIntegerRangeThrows();
    listContainsSurvivesAnEqThatClearsTheList();
    equalsIsTheEqualityOfTheLanguage();
    lazyIteration();
    addAllRootsEveryHandle();
    maxStackBytesStopsRecursion();
    taskArgumentsRoundTrip();
    aFreshValueIsRootedWhileItIsWritten();
    kitest::noDeadlock("timeouts beyond the clock", 60.0, timeoutsBeyondTheClockWait);
    referencesDoNotCrossDispatchers();
    writeBarrierOfANativeTypeKeepsAYoungValue();
    auxRootsOutliveNestedScopes();
    anEmptiedPinnedHandleOutlivesItsVM();
    installTwice();
    aMissingDeserializerIsReported();
    tracebackOfAKiritoError();
    dispatcherSettingsReachWorkers();
    dispatcherSettingsReachSpawnedWorkers();
    parallelWithoutADispatcherRefuses();
    argsIndexPastTheEndThrows();
    aTypeWithoutIterationGivesNothing();
    return RUN_TESTS();
}
