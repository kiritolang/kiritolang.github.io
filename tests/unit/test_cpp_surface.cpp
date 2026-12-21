// C++ only: overloads of the Value API, lazy iteration, root scopes, stack limits, task arguments and timeouts of
// the parallel primitives have no Kirito surface of their own.

#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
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
    CHECK(errorOf([&] { streamIterate(vm, vm.makeInt(1), "unused", [](Handle) { return true; }); }) ==
          "type 'Integer' is not iterable");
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
    return RUN_TESTS();
}
