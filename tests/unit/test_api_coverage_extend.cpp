// The claims of docs/pages/11-cpp-api.md, sections 6 to 14, that no other test checked path by path: a native's
// annotations are not checked; a heap default lives as long as its function; collection is paused inside
// NativeModule::setup; the VM keeps the NativeModule object; install and registerModule replace each other only
// before the first import; a member that captures its module; nativeModuleState for an unknown module; lazy
// iteration preferred by every consumer, an endless sequence, and streamIterate rooting the iterable and every
// element; sliceIndices against CPython's slice algorithm; copy/deepcopy of a native type; the default callKw of a
// native callable; nativeBytes as a collection trigger; the stringify depth boundary; the BytesVal shell; DictVal
// and SetVal against an ordered model under GC pressure; a class from a module file named `module:Class`; the
// accessors of a native module; the EnvValue constructors.
// Why C++ and not a .ki golden: every subject is a C++ class, function, virtual slot or callback an embedder writes
// against (NativeFunction, NativeModule, LazyIterator, Object::callKw/nativeBytes, DictVal, ModuleValue, ...); a
// Kirito program can only use what these produce. The Kirito-visible halves are covered by .ki goldens.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

std::string show(KiritoVM& vm, Handle h) { return vm.stringify(h); }

std::string errorOf(const std::function<void()>& fn) {
    try {
        fn();
    } catch (const KiritoError& e) {
        return e.message();
    }
    return "";
}

// The same for Kirito code, whose `throw "text"` arrives as a KiritoThrow carrying the String.
std::string failureOf(KiritoVM& vm, const std::function<void()>& fn) {
    try {
        fn();
    } catch (const KiritoError& e) {
        return e.message();
    } catch (const KiritoThrow& t) {
        return vm.stringify(t.value);
    }
    return "";
}

std::size_t collections(const KiritoVM& vm) { return vm.gcMinorCount() + vm.gcMajorCount(); }

// ---- section 6 -------------------------------------------------------------------------------------------------

// "The annotations of a native are documentation": inspect shows them, the runtime passes anything.
void signatureAnnotationsAreNotChecked() {
    KiritoVM vm;
    RootScope rs(vm);
    const Handle typed = rs.add(vm.alloc(std::make_unique<NativeFunction>(
        "typed", std::vector<NativeParam>{{"n", "Integer"}, {"s", "String", vm.none()}}, "Bool",
        [](KiritoVM& v, std::span<const Handle> a) -> Handle {
            return v.makeString(v.arena().deref(a[0]).typeName() + "/" + v.arena().deref(a[1]).typeName());
        })));
    vm.registerGlobal("typed", typed);
    CHECK(show(vm, vm.runSource("typed(\"text\", s = 2.5)\n")) == "String/Float");   // neither Integer nor String
    CHECK(show(vm, vm.runSource("typed([1])\n")) == "List/None");
    CHECK(inspectValue(vm, typed) == "typed(n: Integer, s: String = None) -> Bool");  // a String came back, not a Bool
}

// "Root a heap-allocated default": rooted until the function exists, it then lives as long as the function, which
// reports it among its children.
void aHeapDefaultLivesAsLongAsItsFunction() {
    KiritoVM vm;
    {
        RootScope rs(vm);
        const Handle sep = rs.add(vm.makeString(std::string("<") + "sep>"));
        vm.registerGlobal("joined", vm.alloc(std::make_unique<NativeFunction>(
            "joined", std::vector<NativeParam>{{"xs", "List"}, {"sep", "String", sep}}, "String",
            [](KiritoVM& v, std::span<const Handle> raw) -> Handle {
                Args a(v, raw, "joined");
                std::string out;
                for (Value x : a.at(0).items()) out += (out.empty() ? "" : a.at(1).asStringRef("sep")) + x.str();
                return Value(v, out);
            })));
    }   // the scope that rooted the default is gone
    vm.setGcThreshold(1);
    for (int i = 0; i < 30; ++i) {
        CHECK(show(vm, vm.runSource("joined([1000, 2000, 3000])\n")) == "1000<sep>2000<sep>3000");
        (void)vm.makeString("churn " + std::to_string(i));
    }
    CHECK(show(vm, vm.runSource("joined([1000], sep = \"!\")\n")) == "1000");
    CHECK(show(vm, vm.runSource("joined([])\n")).empty());
    const Value fn = Value::adopting(vm, vm.runSource("joined\n"));
    const auto& nf = static_cast<const NativeFunction&>(vm.arena().deref(fn));
    std::vector<Handle> kids;
    nf.children(kids);
    CHECK(kids.size() == 1 && kids[0] == nf.params()[1].defaultValue && vm.arena().holds(kids[0]));
    CHECK(show(vm, kids[0]) == "<sep>");
    vm.setGcThreshold(100000);
}

// ---- section 7 -------------------------------------------------------------------------------------------------

// "inside NativeModule::setup collection is paused": a fresh default rooted by nothing survives allocation churn
// that would collect it at threshold 1, and no collection runs during setup. "The VM keeps the NativeModule object,
// so members can refer to its C++ data": a member reads and changes a field of the module object through `this`.
struct PausedSetupModule : NativeModule {
    std::size_t collectionsDuringSetup = 999;
    int64_t calls = 0;
    std::string name() const override { return "paused"; }
    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();
        const std::size_t before = collections(vm);
        const Handle fresh = vm.makeString(std::string("default ") + "text");   // rooted by nothing
        for (int i = 0; i < 300; ++i) (void)vm.makeString("churn " + std::to_string(i));
        m.fn("echo", {{"s", "String", fresh}}, "String", [](KiritoVM&, std::span<const Handle> a) -> Handle { return a[0]; });
        m.fn("count", [this](KiritoVM& v, std::span<const Handle>) -> Handle { return v.makeInt(1000 + ++calls); });
        m.fn("setupcollections", [this](KiritoVM& v, std::span<const Handle>) -> Handle {
            return v.makeInt(static_cast<int64_t>(collectionsDuringSetup));
        });
        collectionsDuringSetup = collections(vm) - before;
    }
};

void setupPausesCollectionAndTheModuleObjectStays() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    vm.install<PausedSetupModule>();
    CHECK(show(vm, vm.runSource("import(\"paused\").setupcollections()\n")) == "0");
    CHECK(show(vm, vm.runSource("import(\"paused\").echo()\n")) == "default text");
    CHECK(show(vm, vm.runSource("var p = import(\"paused\")\n[p.count(), p.count()]\n")) == "[1001, 1002]");
    vm.collectGarbage();
    CHECK(show(vm, vm.runSource("import(\"paused\").count()\n")) == "1003");
    CHECK(show(vm, vm.runSource("import(\"paused\").echo()\n")) == "default text");
    vm.setGcThreshold(100000);
}

struct InstalledSwap : NativeModule {
    std::string name() const override { return "swap"; }
    void setup(ModuleBuilder& m) override { m.value("tag", Value(m.vm(), "installed")); }
};

std::function<Handle(KiritoVM&)> taggedFactory(std::string tag) {
    return [tag](KiritoVM& v) -> Handle {
        RootScope rs(v);
        const Handle h = rs.add(v.alloc(std::make_unique<ModuleValue>("swap")));
        static_cast<ModuleValue&>(v.arena().deref(h)).setMember(v.arena(), "tag", v.makeString(tag));
        return h;
    };
}

// "A later install or registerModule with the same name replaces the module, unless it has already been imported" —
// across the two kinds of registration, and for registerModule after an import.
void registerModuleReplacesOnlyBeforeImport() {
    {
        KiritoVM vm;
        vm.install<InstalledSwap>();
        vm.registerModule("swap", taggedFactory("factory"));
        CHECK(show(vm, vm.runSource("import(\"swap\").tag\n")) == "factory");
    }
    {
        KiritoVM vm;
        vm.registerModule("swap", taggedFactory("factory"));
        vm.install<InstalledSwap>();
        CHECK(show(vm, vm.runSource("import(\"swap\").tag\n")) == "installed");
    }
    {
        KiritoVM vm;
        int calls = 0;
        vm.registerModule("swap", [&calls](KiritoVM& v) { ++calls; return taggedFactory("first")(v); });
        const Handle first = vm.importModule("swap");
        vm.registerModule("swap", taggedFactory("second"));
        vm.install<InstalledSwap>();
        CHECK(vm.importModule("swap") == first);
        CHECK(show(vm, vm.runSource("import(\"swap\").tag\n")) == "first");
        CHECK(calls == 1);
    }
}

// "A member function can reach its siblings through m.moduleHandle() ... capture the handle in the function's
// captures too; ... build that member yourself and add it with value."
struct ReloadModule : NativeModule {
    std::string name() const override { return "reloadable"; }
    void setup(ModuleBuilder& m) override {
        m.value("unit", Value(m.vm(), std::string("c") + "m"));
        const Handle mod = m.moduleHandle();
        NativeFn impl = [mod](KiritoVM& v, std::span<const Handle>) -> Handle { return Value(v, mod).getAttr("unit"); };
        m.value("reload", m.vm().alloc(std::make_unique<NativeFunction>("reload", impl, std::vector<Handle>{mod})));
    }
};

void aMemberCapturingItsModule() {
    KiritoVM vm;
    vm.install<ReloadModule>();
    vm.setGcThreshold(1);
    const Handle mod = vm.importModule("reloadable");
    PinnedHandle reload(vm, vm.runSource("import(\"reloadable\").reload\n"));
    std::vector<Handle> kids;
    static_cast<const NativeFunction&>(vm.arena().deref(reload)).children(kids);
    CHECK(kids.size() == 1 && kids[0] == mod);
    for (int i = 0; i < 20; ++i) CHECK(reload.value().call({}).str() == "cm");
    static_cast<ModuleValue&>(vm.arena().deref(mod)).setMember(vm.arena(), "unit", vm.makeString(std::string("m") + "m"));
    CHECK(reload.value().call({}).str() == "mm");                       // the sibling is read at call time
    CHECK(show(vm, vm.runSource("import(\"reloadable\").reload()\n")) == "mm");
    vm.setGcThreshold(100000);
}

struct UnusedState : NativeModuleState {};

// nativeModuleState "imports the module if no code has yet": an unknown name fails as that import does.
void nativeModuleStateOfAnUnknownModule() {
    KiritoVM vm;
    CHECK(errorOf([&] { (void)nativeModuleState<UnusedState>(vm, "no_such_module_here"); }) ==
          "no module named 'no_such_module_here'");
}

// ---- section 8: iteration --------------------------------------------------------------------------------------

// Counts down from `from` in thousands (3000, 2000, 1000: never interned). The cursor reads `from` through `self` at
// every pull, so an iterable that nobody rooted would be a dangling handle by the second pull. iterate() is the eager
// form for C++ callers; `eager` counts its calls.
struct Countdown : NativeClass<Countdown> {
    static constexpr const char* kTypeName = "Countdown";
    int64_t from;
    int* eager;
    Countdown(int64_t n, int* e) : from(n), eager(e) {}

    struct Cursor : LazyIterator {
        Handle self;
        int64_t done = 0;
        explicit Cursor(Handle s) : self(s) {}
        std::optional<Handle> next(KiritoVM& vm) override {
            const auto& c = static_cast<const Countdown&>(vm.arena().deref(self));
            if (done >= c.from) return std::nullopt;
            return vm.makeInt((c.from - done++) * 1000);
        }
    };
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle self) override { return std::make_unique<Cursor>(self); }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        ++*eager;
        std::vector<Handle> out;
        RootScope rs(vm);
        for (int64_t k = from; k > 0; --k) out.push_back(rs.add(vm.makeInt(k * 1000)));
        return out;
    }
};

// "for, map, zip, List(...), sum and the rest prefer it over iterate"; Value::items() needs all elements at once.
void lazyIterationIsPreferredByEveryConsumer() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    int eager = 0;
    vm.registerGlobal("c", vm.alloc(std::make_unique<Countdown>(3, &eager)));
    struct Row { const char* source; const char* result; };
    const Row rows[] = {
        {"var s = 0\nfor x in c:\n    s = s + x\ns", "6000"},
        {"List(c)", "[3000, 2000, 1000]"},
        {"List(map(Function(x): return x + 1, c))", "[3001, 2001, 1001]"},
        {"List(filter(Function(x): return x > 1500, c))", "[3000, 2000]"},
        {"List(zip(c, [1, 2]))", "[[3000, 1], [2000, 2]]"},
        {"List(enumerate(c))", "[[0, 3000], [1, 2000], [2, 1000]]"},
        {"sum(c)", "6000"},
        {"sorted(c)", "[1000, 2000, 3000]"},
        {"reversed(c)", "[1000, 2000, 3000]"},
        {"min(c)", "1000"},
        {"max(c)", "3000"},
        {"any(c)", "True"},
        {"all(c)", "True"},
        {"len(Set(c))", "3"},
    };
    for (const Row& row : rows) {
        eager = 0;
        const std::string got = show(vm, vm.runSource(std::string(row.source) + "\n"));
        if (got != row.result || eager != 0)
            std::fprintf(stderr, "  %s: got %s, iterate() called %d time(s)\n", row.source, got.c_str(), eager);
        CHECK(got == row.result);
        CHECK(eager == 0);
    }
    eager = 0;
    const std::vector<Value> all = Value(vm, vm.runSource("c\n")).items();
    CHECK(eager == 1 && all.size() == 3 && all[0].asInt() == 3000 && all[2].asInt() == 1000);
    vm.setGcThreshold(100000);
}

// An endless sequence: only lazyIterate, no List in memory.
struct Naturals : NativeClass<Naturals> {
    static constexpr const char* kTypeName = "Naturals";
    struct Cursor : LazyIterator {
        int64_t i = 1000;
        std::optional<Handle> next(KiritoVM& vm) override { return vm.makeInt(i++); }
    };
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override { return std::make_unique<Cursor>(); }
};

void anEndlessLazySequence() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    vm.registerGlobal("nat", vm.alloc(std::make_unique<Naturals>()));
    CHECK(show(vm, vm.runSource("var s = 0\nfor x in nat:\n    if x > 1004:\n        break\n    s = s + x\ns\n")) ==
          "5010");                                                    // 1000 + 1001 + 1002 + 1003 + 1004
    CHECK(show(vm, vm.runSource("List(zip(nat, [7, 8]))\n")) == "[[1000, 7], [1001, 8]]");
    CHECK(show(vm, vm.runSource("var out = []\nfor i, x in enumerate(nat):\n    if i == 3:\n        break\n"
                                "    out.append(x)\nout\n")) == "[1000, 1001, 1002]");
    int seen = 0;
    streamIterate(vm, vm.runSource("nat\n"), "unused", [&](Handle h) { return Value(vm, h).asInt() == 1000 + seen++ && seen < 50; });
    CHECK(seen == 50);
    vm.setGcThreshold(100000);
}

// A type with only the eager form, whose elements are fresh Floats nobody else holds.
struct FreshHalves : NativeClass<FreshHalves> {
    static constexpr const char* kTypeName = "FreshHalves";
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        std::vector<Handle> out;
        RootScope rs(vm);
        for (int k = 0; k < 6; ++k) out.push_back(rs.add(vm.makeFloat(k + 0.5)));
        return out;
    }
};

// "The iterable itself (self) is rooted for you" by the Kirito consumers: a temporary native iterable that nothing else
// holds, whose cursor reads it through `self` at every pull, survives a loop body and callbacks that allocate.
// streamIterate "roots every element while fn runs", in the lazy and in the eager form; the iterable passed to it is
// the caller's to root, as every Handle given to the C++ API is.
void iterablesAndTheirElementsStayRooted() {
    KiritoVM vm;
    int eager = 0;
    vm.registerGlobal("countdown", vm.alloc(std::make_unique<NativeFunction>(
        "countdown", [&eager](KiritoVM& v, std::span<const Handle> a) -> Handle {
            return v.alloc(std::make_unique<Countdown>(Args(v, a, "countdown").at(0).asInt("n"), &eager));
        })));
    vm.setGcThreshold(1);
    CHECK(show(vm, vm.runSource("var s = []\nfor x in countdown(4):\n    var junk = [String(x), [x]]\n    s.append(x)\ns\n")) ==
          "[4000, 3000, 2000, 1000]");
    CHECK(show(vm, vm.runSource("sum(countdown(4))\n")) == "10000");
    CHECK(show(vm, vm.runSource("List(map(Function(x): return [x // 1000], countdown(3)))\n")) == "[[3], [2], [1]]");
    CHECK(eager == 0);

    RootScope rs(vm);
    std::vector<int64_t> lazyValues;
    streamIterate(vm, rs.add(vm.alloc(std::make_unique<Countdown>(5, &eager))), "unused", [&](Handle h) {
        for (int k = 0; k < 5; ++k) (void)vm.makeString("churn " + std::to_string(k));
        lazyValues.push_back(Value(vm, h).asInt());
        return true;
    });
    CHECK((lazyValues == std::vector<int64_t>{5000, 4000, 3000, 2000, 1000}) && eager == 0);
    std::vector<double> eagerValues;
    streamIterate(vm, rs.add(vm.alloc(std::make_unique<FreshHalves>())), "unused", [&](Handle h) {
        for (int k = 0; k < 5; ++k) (void)vm.makeString("churn " + std::to_string(k));
        eagerValues.push_back(Value(vm, h).asFloat());
        return true;
    });
    CHECK((eagerValues == std::vector<double>{0.5, 1.5, 2.5, 3.5, 4.5, 5.5}));
    // Stopping early pulls no further element of the lazy form.
    int pulls = 0;
    streamIterate(vm, rs.add(vm.alloc(std::make_unique<Countdown>(5, &eager))), "unused", [&](Handle) { return ++pulls < 2; });
    CHECK(pulls == 2);
    vm.setGcThreshold(100000);
}

// ---- section 8: sliceIndices -----------------------------------------------------------------------------------

// CPython's PySlice_Unpack + PySlice_AdjustIndices followed by the range walk, for 0 <= len <= 64: the oracle.
std::vector<int64_t> pythonSlice(int64_t len, std::optional<int64_t> a, std::optional<int64_t> b, int64_t step) {
    const bool back = step < 0;
    const auto adjust = [&](std::optional<int64_t> v, int64_t omitted) -> int64_t {
        if (!v) return omitted;
        int64_t x = *v;
        if (x < 0) x = x < -len ? (back ? -1 : 0) : x + len;
        else if (x >= len) x = back ? len - 1 : len;
        return x;
    };
    const int64_t start = adjust(a, back ? len - 1 : 0), stop = adjust(b, back ? -1 : len);
    const uint64_t mag = back ? uint64_t{0} - static_cast<uint64_t>(step) : static_cast<uint64_t>(step);
    std::vector<int64_t> out;
    const int64_t span = back ? start - stop : stop - start;   // both within [-1, 64]
    if (span <= 0) return out;
    const uint64_t count = (static_cast<uint64_t>(span) - 1) / mag + 1;
    for (uint64_t k = 0; k < count; ++k)
        out.push_back(back ? start - static_cast<int64_t>(k * mag) : start + static_cast<int64_t>(k * mag));
    return out;
}

void sliceIndicesAgainstCPython() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    constexpr int64_t kMin = std::numeric_limits<int64_t>::min(), kMax = std::numeric_limits<int64_t>::max();
    std::mt19937_64 rng(20261222);
    const auto uniform = [&](int64_t lo, int64_t hi) {
        return lo + static_cast<int64_t>(rng() % static_cast<uint64_t>(hi - lo + 1));
    };
    int mismatches = 0;
    for (int iter = 0; iter < 4000; ++iter) {
        const int64_t len = uniform(0, 40);
        const auto bound = [&]() -> std::optional<int64_t> {
            switch (rng() % 4) {
                case 0: return std::nullopt;
                case 1: {
                    const int64_t edges[] = {kMin, kMin + 1, kMax, kMax - 1, -len - 1, -len, -len + 1, -1, 0, 1,
                                             len - 1, len, len + 1};
                    return edges[rng() % std::size(edges)];
                }
                default: return uniform(-50, 50);
            }
        };
        const std::optional<int64_t> a = bound(), b = bound();
        std::optional<int64_t> step;
        switch (rng() % 5) {
            case 0: break;
            case 1: { const int64_t edges[] = {kMin, kMin + 1, kMax, -1, 1, len, -len - 1}; step = edges[rng() % std::size(edges)]; break; }
            default: { int64_t s = 0; while (s == 0) s = uniform(-12, 12); step = s; }
        }
        if (step == 0) continue;   // len 0 with step `len`: the zero step is its own case below
        RootScope rs(vm);
        const auto handle = [&](std::optional<int64_t> x) { return x ? rs.add(vm.makeInt(*x)) : vm.none(); };
        const Handle ha = handle(a), hb = handle(b), hs = handle(step);
        const std::vector<int64_t> got = sliceIndices(vm, len, ha, hb, hs);
        const std::vector<int64_t> want = pythonSlice(len, a, b, step.value_or(1));
        if (got != want) {
            if (++mismatches <= 5)
                std::fprintf(stderr, "  sliceIndices(len %lld, %s, %s, %s): %zu indices, CPython %zu\n",
                             static_cast<long long>(len), a ? std::to_string(*a).c_str() : "None",
                             b ? std::to_string(*b).c_str() : "None", step ? std::to_string(*step).c_str() : "None",
                             got.size(), want.size());
        }
    }
    CHECK(mismatches == 0);
    CHECK(errorOf([&] { (void)sliceIndices(vm, 0, vm.none(), vm.none(), vm.makeInt(0)); }) == "slice step cannot be zero");
    vm.setGcThreshold(100000);
}

// ---- section 8: serialization through copy ---------------------------------------------------------------------

struct Tally : NativeClass<Tally> {
    static constexpr const char* kTypeName = "Tally";
    int64_t total = 0;
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "total") return vm.makeInt(total);
        if (name == "_getstate_")
            return makeMethod(vm, "_getstate_", {}, [self](KiritoVM& v, std::span<const Handle>) -> Handle {
                return v.makeInt(static_cast<Tally&>(v.arena().deref(self)).total);
            }, {self});
        if (name == "_setstate_")
            return makeMethod(vm, "_setstate_", {"state"}, [self](KiritoVM& v, std::span<const Handle> a) -> Handle {
                static_cast<Tally&>(v.arena().deref(self)).total = Args(v, a, "_setstate_").at(0).asInt("state");
                return v.none();
            }, {self}, 1);
        return Object::getAttr(vm, self, name);
    }
};
struct Sealed : NativeClass<Sealed> {
    static constexpr const char* kTypeName = "Sealed";
};

// "serialize, dump and copy then handle the type": copy and deepcopy rebuild a native value through the registered
// deserializer, as a new object; deepcopy keeps two references to one value shared; a type without _getstate_ is
// refused with copy's own prefix. Fresh, non-interned states under GC threshold 1.
void serializableNativeTypeCopies() {
    KiritoVM vm;
    vm.registerDeserializer("Tally", [](KiritoVM& v, Handle) -> Handle { return v.alloc(std::make_unique<Tally>()); });
    vm.registerGlobal("Tally", vm.alloc(std::make_unique<NativeFunction>(
        "Tally", std::vector<NativeParam>{{"total", "Integer"}}, "Tally", [](KiritoVM& v, std::span<const Handle> a) -> Handle {
            auto t = std::make_unique<Tally>();
            t->total = Args(v, a, "Tally").at(0).asInt("total");
            return v.alloc(std::move(t));
        })));
    vm.registerGlobal("sealed", vm.alloc(std::make_unique<Sealed>()));
    vm.setGcThreshold(1);
    CHECK(show(vm, vm.runSource("var cp = import(\"copy\")\nvar t = Tally(1000003)\nvar c = cp.copy(t)\n"
                                "[c.total, c == t, type(c)]\n")) == "[1000003, False, 'Tally']");
    CHECK(show(vm, vm.runSource("var cp = import(\"copy\")\nvar t = Tally(2000003)\nvar d = cp.deepcopy([t, t])\n"
                                "[d[0].total, d[0] == d[1], d[0] == t]\n")) == "[2000003, True, False]");
    CHECK(show(vm, vm.runSource("var s = import(\"serialize\")\nvar back = s.loads(s.dumps([Tally(3000003), Tally(4000003)]))\n"
                                "[back[0].total, back[1].total]\n")) == "[3000003, 4000003]");
    const std::string sealed = failureOf(vm, [&] { vm.runSource("import(\"copy\").copy(sealed)\n"); });
    const std::string refused = "cannot copy an unserializable value: cannot serialize type 'Sealed'";
    CHECK(sealed.find(refused) != std::string::npos);
    CHECK(failureOf(vm, [&] { vm.runSource("import(\"copy\").deepcopy([sealed])\n"); }).find(refused) != std::string::npos);
    vm.setGcThreshold(100000);
}

// ---- section 10 ------------------------------------------------------------------------------------------------

// A callable that overrides call() only.
struct Adder : NativeClass<Adder> {
    static constexpr const char* kTypeName = "Adder";
    Handle call(KiritoVM& vm, std::span<const Handle> args) override {
        int64_t sum = 0;
        for (Handle a : args) sum += Value(vm, a).asInt("Adder argument");
        return vm.makeInt(sum);
    }
};

// The default callKw: "call() if none, else refuses them" with `type '<T>' is not callable with keyword arguments`,
// for every path that calls with keywords (callKw itself, applyCall, a Kirito call).
void callKwDefaultOfANativeCallable() {
    KiritoVM vm;
    RootScope rs(vm);
    const Handle adder = rs.add(vm.alloc(std::make_unique<Adder>()));
    Object& obj = vm.arena().deref(adder);
    const std::vector<Handle> args{rs.add(vm.makeInt(1000)), rs.add(vm.makeInt(2000))};
    const std::vector<NamedArg> named{{"k", vm.makeInt(1)}};
    CHECK(show(vm, obj.callKw(vm, args, {})) == "3000");
    CHECK(show(vm, applyCall(vm, adder, args, {})) == "3000");
    CHECK(show(vm, obj.callKw(vm, {}, {})) == "0");
    CHECK(Value(vm, adder).call({1000, 2000}).asInt() == 3000);
    CHECK(errorOf([&] { (void)obj.callKw(vm, args, named); }) == "type 'Adder' is not callable with keyword arguments");
    CHECK(errorOf([&] { (void)applyCall(vm, adder, {}, named); }) == "type 'Adder' is not callable with keyword arguments");
    vm.registerGlobal("adder", adder);
    CHECK(show(vm, vm.runSource("adder(1000, 2000)\n")) == "3000");
    CHECK(errorOf([&] { vm.runSource("adder(1000, k = 2000)\n"); }) == "type 'Adder' is not callable with keyword arguments");
}

// A native type whose nativeBytes() is what it was built with.
struct Heavy : NativeClass<Heavy> {
    static constexpr const char* kTypeName = "Heavy";
    std::size_t bytes;
    explicit Heavy(std::size_t b) : bytes(b) {}
    std::size_t nativeBytes() const override { return bytes; }
};

// "The collector weighs it": a minor collection also runs once 32 MB of nativeBytes have been allocated since the
// last collection (the cadence section), with no help from the allocation count.
void nativeBytesMakeACollectionDue() {
    KiritoVM vm;
    vm.collectGarbage();
    const std::size_t start = collections(vm);
    for (int i = 0; i < 8; ++i) (void)vm.alloc(std::make_unique<Heavy>(0));
    CHECK(collections(vm) == start);                                    // 8 allocations: far from any count trigger
    for (int i = 0; i < 4; ++i) (void)vm.alloc(std::make_unique<Heavy>(std::size_t{6} << 20));   // 24 MB: below 32
    CHECK(collections(vm) == start);
    for (int i = 0; i < 4; ++i) (void)vm.alloc(std::make_unique<Heavy>(std::size_t{6} << 20));   // 48 MB in all
    CHECK(collections(vm) > start);
}

// A container written with stringifyGuarded + stringifyChild.
struct Wrap : NativeClass<Wrap> {
    static constexpr const char* kTypeName = "Wrap";
    Handle inner;
    explicit Wrap(Handle h) : inner(h) {}
    void children(std::vector<Handle>& out) const override { out.push_back(inner); }
    std::string str(StringifyCtx& ctx) const override {
        return stringifyGuarded(this, ctx, "W(", ")", [&] { return stringifyChild(ctx, inner); });
    }
};

// stringifyGuarded "throws past a nesting depth of 1000": 1000 levels print, 1001 throw, and the next stringify of
// the 1000 levels prints again.
void stringifyDepthBoundary() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle h = vm.makeInt(7);
    for (int k = 0; k < 1000; ++k) h = rs.add(vm.alloc(std::make_unique<Wrap>(h)));
    std::string want;
    for (int k = 0; k < 1000; ++k) want += "W(";
    want += "7";
    for (int k = 0; k < 1000; ++k) want += ")";
    CHECK(vm.stringify(h) == want);
    const Handle deeper = rs.add(vm.alloc(std::make_unique<Wrap>(h)));
    CHECK(errorOf([&] { (void)vm.stringify(deeper); }) == "structure too deeply nested to stringify");
    CHECK(vm.stringify(h) == want);
}

// ---- section 11 ------------------------------------------------------------------------------------------------

// BytesVal(): "an empty shell, only for the deserializer to fill"; `_setstate_` fills it once and refuses a built
// value (the refusal of a Bytes made in Kirito is in a .ki golden).
void bytesShellIsFilledOnce() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    const BytesVal loose;
    CHECK(!loose.initialized_ && loose.data.empty());
    const BytesVal built(std::string("\x00\x01", 2));
    CHECK(built.initialized_ && built.data == std::string("\x00\x01", 2));
    RootScope rs(vm);
    const Handle shell = rs.add(vm.alloc(std::make_unique<BytesVal>()));
    Value setstate = Value(vm, shell).getAttr("_setstate_");
    CHECK(setstate.call({std::string("\x01\xc3\xbf" "A")}).isNone());   // latin-1 text: U+0001, U+00FF, 'A'
    const auto& b = static_cast<const BytesVal&>(vm.arena().deref(shell));
    CHECK(b.initialized_ && b.data == std::string("\x01\xff" "A", 3));
    CHECK(Value(vm, shell).getAttr("_getstate_").call({}).str() == "\x01\xc3\xbf" "A");
    CHECK(errorOf([&] { (void)setstate.call({std::string("x")}); }) ==
          "Bytes _setstate_: cannot re-initialize an established Bytes (it is immutable once built)");
    CHECK(b.data == std::string("\x01\xff" "A", 3));
    vm.setGcThreshold(100000);
}

// DictVal against an ordered model, seeded, under GC threshold 1 with fresh String keys and non-interned values:
// insertion order (an overwrite keeps its place, a removed key comes back at the end), find, take, remove,
// popArbitrary (the last entry), clear.
void dictValAgainstAnOrderedModel() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    RootScope rs(vm);
    const Handle dh = rs.add(vm.runSource("{}\n"));
    auto& d = static_cast<DictVal&>(vm.arena().deref(dh));
    std::vector<std::pair<std::string, int64_t>> model;
    const auto at = [&](const std::string& k) {
        for (std::size_t i = 0; i < model.size(); ++i)
            if (model[i].first == k) return static_cast<std::ptrdiff_t>(i);
        return std::ptrdiff_t{-1};
    };
    std::mt19937_64 rng(1122);
    int bad = 0;
    for (int op = 0; op < 3000; ++op) {
        RootScope step(vm);
        const std::string k = "key" + std::to_string(rng() % 40);
        const Handle key = step.add(vm.makeString(k));
        const int64_t v = 1000000 + op;
        const std::ptrdiff_t i = at(k);
        switch (rng() % 10) {
            case 0: case 1: case 2: case 3: {
                d.set(vm.arena(), key, vm.makeInt(v));
                if (i >= 0) model[static_cast<std::size_t>(i)].second = v;
                else model.emplace_back(k, v);
                break;
            }
            case 4: case 5: {
                const Handle* f = d.find(vm.arena(), key);
                if ((f != nullptr) != (i >= 0) || (f && Value(vm, *f).asInt() != model[static_cast<std::size_t>(i)].second)) ++bad;
                break;
            }
            case 6: {
                const std::optional<Handle> t = d.take(vm.arena(), key);
                if (t.has_value() != (i >= 0) || (t && Value(vm, *t).asInt() != model[static_cast<std::size_t>(i)].second)) ++bad;
                if (i >= 0) model.erase(model.begin() + i);
                break;
            }
            case 7: {
                if (d.remove(vm.arena(), key) != (i >= 0)) ++bad;
                if (i >= 0) model.erase(model.begin() + i);
                break;
            }
            case 8: {
                if (model.empty()) {
                    if (errorOf([&] { (void)d.popArbitrary(); }) != "popitem: dictionary is empty") ++bad;
                    break;
                }
                const auto [pk, pv] = d.popArbitrary();
                if (Value(vm, pk).asStringRef() != model.back().first || Value(vm, pv).asInt() != model.back().second) ++bad;
                model.pop_back();
                break;
            }
            default:
                if (rng() % 40 == 0) { d.clear(); model.clear(); }
        }
        if (d.count != model.size()) ++bad;
        if (op % 25 == 0) {
            const auto pairs = d.pairs();
            const auto keys = d.keys();
            if (pairs.size() != model.size() || keys.size() != model.size()) { ++bad; continue; }
            for (std::size_t j = 0; j < model.size(); ++j)
                if (Value(vm, pairs[j].first).asStringRef() != model[j].first || Value(vm, pairs[j].second).asInt() != model[j].second ||
                    keys[j] != pairs[j].first)
                    ++bad;
        }
    }
    CHECK(bad == 0);
    CHECK_THROWS_MSG(d.set(vm.arena(), rs.add(vm.makeFloat(std::numeric_limits<double>::quiet_NaN())), vm.none()),
                     "NaN cannot be used as a Dict or Set key");
    CHECK(d.count == model.size());
    vm.setGcThreshold(100000);
}

// SetVal against an ordered model, the same way.
void setValAgainstAnOrderedModel() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    RootScope rs(vm);
    const Handle sh = rs.add(vm.runSource("Set()\n"));
    auto& s = static_cast<SetVal&>(vm.arena().deref(sh));
    std::vector<std::string> model;
    const auto at = [&](const std::string& k) {
        for (std::size_t i = 0; i < model.size(); ++i)
            if (model[i] == k) return static_cast<std::ptrdiff_t>(i);
        return std::ptrdiff_t{-1};
    };
    std::mt19937_64 rng(2211);
    int bad = 0;
    for (int op = 0; op < 3000; ++op) {
        RootScope step(vm);
        const std::string k = "elem" + std::to_string(rng() % 40);
        const Handle h = step.add(vm.makeString(k));
        const std::ptrdiff_t i = at(k);
        switch (rng() % 8) {
            case 0: case 1: case 2:
                if (s.add(vm.arena(), h) != (i < 0)) ++bad;
                if (i < 0) model.push_back(k);
                break;
            case 3: case 4:
                if (s.contains(vm.arena(), h) != (i >= 0)) ++bad;
                break;
            case 5:
                if (s.remove(vm.arena(), h) != (i >= 0)) ++bad;
                if (i >= 0) model.erase(model.begin() + i);
                break;
            case 6:
                if (model.empty()) {
                    if (errorOf([&] { (void)s.popArbitrary(); }) != "pop from an empty Set") ++bad;
                    break;
                }
                if (Value(vm, s.popArbitrary()).asStringRef() != model.back()) ++bad;
                model.pop_back();
                break;
            default:
                if (rng() % 40 == 0) { s.clear(); model.clear(); }
        }
        if (s.count != model.size()) ++bad;
        if (op % 25 == 0) {
            const auto items = s.items();
            if (items.size() != model.size()) { ++bad; continue; }
            for (std::size_t j = 0; j < model.size(); ++j)
                if (Value(vm, items[j]).asStringRef() != model[j]) ++bad;
        }
    }
    CHECK(bad == 0);
    vm.setGcThreshold(100000);
}

// ---- sections 12 and 13 ----------------------------------------------------------------------------------------

// ClassValue::name is "module:Class" for a class from an imported module file, the bare name in the main script.
void aClassFromAModuleIsNamedWithIt() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("ki_class_name_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    std::ofstream(dir / "geo.ki") << "class Point:\n    var x = 1\n";
    {
        KiritoVM vm;
        vm.addLibPath(dir.string());
        RootScope rs(vm);
        const Handle fromModule = rs.add(vm.runSource("import(\"geo\").Point\n"));
        const Handle local = rs.add(vm.runSource("class Point:\n    var x = 2\nPoint\n"));
        const auto& m = static_cast<const ClassValue&>(vm.arena().deref(fromModule));
        const auto& l = static_cast<const ClassValue&>(vm.arena().deref(local));
        CHECK(m.name == "geo:Point" && classBareName(m.name) == "Point");
        CHECK(l.name == "Point");
        CHECK(!m.hasBase);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

struct Units : NativeModule {
    std::string name() const override { return "units"; }
    void setup(ModuleBuilder& m) override {
        m.value("unit", Value(m.vm(), "cm"));
        m.fn("scale", [](KiritoVM& v, std::span<const Handle>) -> Handle { return v.makeInt(10); }).alias("factor", "scale");
    }
};

// A native module (not live): `members` holds everything, and member / memberList read it; an unknown name is nullopt.
void aNativeModuleReadsThroughMemberAccessors() {
    KiritoVM vm;
    vm.install<Units>();
    const Handle h = vm.importModule("units");
    const auto& mod = static_cast<const ModuleValue&>(vm.arena().deref(h));
    CHECK(!mod.isLive() && mod.name() == "units" && mod.members.size() == 3);
    const std::optional<Handle> unit = mod.member(vm, "unit");
    CHECK(unit && show(vm, *unit) == "cm" && *unit == mod.members.at("unit"));
    CHECK(mod.member(vm, "factor") == mod.member(vm, "scale"));
    CHECK(!mod.member(vm, "missing") && !mod.member(vm, ""));
    const auto list = mod.memberList(vm);
    std::vector<std::string> names;
    for (const auto& [n, mh] : list) {
        names.push_back(n);
        CHECK(mod.members.at(n) == mh);
    }
    std::sort(names.begin(), names.end());
    CHECK((names == std::vector<std::string>{"factor", "scale", "unit"}));
    const auto& math = static_cast<const ModuleValue&>(vm.arena().deref(vm.importModule("math")));
    CHECK(!math.isLive() && math.member(vm, "sqrt").has_value() && math.memberList(vm).size() == math.members.size());
}

// EnvValue(): no parent; EnvValue(parent): that parent. vm.ellipsis() is interned.
void smallConstructorFacts() {
    KiritoVM vm;
    const EnvValue top;
    CHECK(!top.hasParent() && top.size() == 0 && !top.findLocal("x"));
    CHECK(top.kind() == ValueKind::Environment);
    const EnvValue child(vm.global());
    CHECK(child.hasParent() && child.parent() == vm.global());
    CHECK(vm.ellipsis() == vm.ellipsis() && show(vm, vm.ellipsis()) == "...");
}

}  // namespace

int main() {
    signatureAnnotationsAreNotChecked();
    aHeapDefaultLivesAsLongAsItsFunction();
    setupPausesCollectionAndTheModuleObjectStays();
    registerModuleReplacesOnlyBeforeImport();
    aMemberCapturingItsModule();
    nativeModuleStateOfAnUnknownModule();
    lazyIterationIsPreferredByEveryConsumer();
    anEndlessLazySequence();
    iterablesAndTheirElementsStayRooted();
    sliceIndicesAgainstCPython();
    serializableNativeTypeCopies();
    callKwDefaultOfANativeCallable();
    nativeBytesMakeACollectionDue();
    stringifyDepthBoundary();
    bytesShellIsFilledOnce();
    dictValAgainstAnOrderedModel();
    setValAgainstAnOrderedModel();
    aClassFromAModuleIsNamedWithIt();
    aNativeModuleReadsThroughMemberAccessors();
    smallConstructorFacts();
    return RUN_TESTS();
}
