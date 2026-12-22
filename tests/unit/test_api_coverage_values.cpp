// The C++ API claims that need two code paths or a C++-only hook to check (docs/pages/11-cpp-api.md, sections 3, 5,
// 8, 15 and 16):
//  * "Operators match Kirito bit-for-bit": every Value operator against the same operator compiled into a Kirito
//    function, over a grid of values at the edges (int64 limits, -0.0, inf, NaN, empty and non-ASCII text, every
//    container) and a seeded random sample, outcome by outcome (result type and text, or the error message).
//  * ObjectArena::requireLive called directly, and kDefaultMaxCallDepth as the depth a VM and a dispatcher allow.
//  * The protocol-slot table of section 8: which slot each piece of Kirito syntax reaches, with which arguments,
//    exactly once, and which syntax reaches none (==, the reflected `3 * p`).
// Why C++ and not a .ki golden: the subjects are C++ operators, a C++ arena member, a C++ constant and the C++
// virtual slots of a native type; a Kirito program can only run the compiled side of the comparison.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

// What one evaluation came to: the result's type and text, or the error it threw.
std::string outcomeOf(KiritoVM& vm, const std::function<Value()>& eval) {
    try {
        const Value r = eval();
        return r.typeName() + ":" + r.str();
    } catch (const KiritoError& e) {
        return "error:" + e.message();
    } catch (const KiritoThrow& t) {
        return "thrown:" + vm.stringify(t.value);
    }
}

struct BinaryCase {
    const char* kirito;                                        // the operator as Kirito writes it
    std::function<Value(const Value&, const Value&)> viaApi;   // the same through the C++ Value API
};

std::vector<BinaryCase> binaryCases(KiritoVM& vm) {
    const auto b = [&vm](bool x) { return Value(vm, x); };
    return {
        {"a + b", [](const Value& x, const Value& y) { return x + y; }},
        {"a - b", [](const Value& x, const Value& y) { return x - y; }},
        {"a * b", [](const Value& x, const Value& y) { return x * y; }},
        {"a / b", [](const Value& x, const Value& y) { return x / y; }},
        {"a // b", [](const Value& x, const Value& y) { return x.floordiv(y); }},
        {"a % b", [](const Value& x, const Value& y) { return x % y; }},
        {"a ** b", [](const Value& x, const Value& y) { return x.pow(y); }},
        {"a == b", [b](const Value& x, const Value& y) { return b(x == y); }},
        {"a != b", [b](const Value& x, const Value& y) { return b(x != y); }},
        {"a < b", [b](const Value& x, const Value& y) { return b(x < y); }},
        {"a <= b", [b](const Value& x, const Value& y) { return b(x <= y); }},
        {"a > b", [b](const Value& x, const Value& y) { return b(x > y); }},
        {"a >= b", [b](const Value& x, const Value& y) { return b(x >= y); }},
        {"a in b", [b](const Value& x, const Value& y) { return b(y.contains(x)); }},
        {"a == b", [b](const Value& x, const Value& y) { return b(x.equals(y)); }},
    };
}

// The edges of every kind an operator dispatches on. Each is built by Kirito, so it is the value a program has.
const std::vector<std::string> kGrid = {
    "0", "1", "-1", "7", "-3", "2", "256", "257", "63", "4611686018427387904", "9223372036854775807",
    "(-9223372036854775807 - 1)", "0.0", "-0.0", "1.5", "-2.5", "0.1", "1e308", "(1e308 * 10)", "(-(1e308 * 10))",
    "((1e308 * 10) - (1e308 * 10))", "True", "False", "None", "\"\"", "\"ab\"", "\"\xc3\xa9\xf0\x9f\x98\x80\"",
    "[]", "[1, 2]", "[1, [2.5]]", "{}", "{\"a\": 1}", "Set([1, 2])", "Set()", "Bytes([1, 2])", "Bytes()",
};

void operatorsMatchCompiledKirito() {
    KiritoVM vm;
    std::vector<Value> values;
    for (const std::string& src : kGrid) values.push_back(Value::adopting(vm, vm.runSource(src + "\n")));
    std::size_t compared = 0;
    for (const BinaryCase& c : binaryCases(vm)) {
        const Value compiled = Value::adopting(vm, vm.runSource(std::string("Function(a, b): return ") + c.kirito + "\n"));
        for (std::size_t i = 0; i < values.size(); ++i)
            for (std::size_t j = 0; j < values.size(); ++j) {
                const Value &a = values[i], &bv = values[j];
                const std::string want = outcomeOf(vm, [&] { return compiled.call({a, bv}); });
                const std::string got = outcomeOf(vm, [&] { return c.viaApi(a, bv); });
                if (got != want)
                    std::fprintf(stderr, "  %s with a = %s, b = %s: Kirito %s, C++ %s\n", c.kirito, kGrid[i].c_str(),
                                 kGrid[j].c_str(), want.c_str(), got.c_str());
                CHECK(got == want);
                ++compared;
            }
    }
    CHECK(compared == 15 * kGrid.size() * kGrid.size());
    // The unary operators and truthiness.
    const Value neg = Value::adopting(vm, vm.runSource("Function(a): return -a\n"));
    const Value notOf = Value::adopting(vm, vm.runSource("Function(a): return not a\n"));
    const Value truth = Value::adopting(vm, vm.runSource("Function(a): return Bool(a)\n"));
    for (std::size_t i = 0; i < values.size(); ++i) {
        const Value& a = values[i];
        CHECK(outcomeOf(vm, [&] { return -a; }) == outcomeOf(vm, [&] { return neg.call({a}); }));
        CHECK(outcomeOf(vm, [&] { return Value(vm, !a); }) == outcomeOf(vm, [&] { return notOf.call({a}); }));
        CHECK(outcomeOf(vm, [&] { return Value(vm, static_cast<bool>(a)); }) == outcomeOf(vm, [&] { return truth.call({a}); }));
        CHECK(outcomeOf(vm, [&] { return Value(vm, a.truthy()); }) == outcomeOf(vm, [&] { return truth.call({a}); }));
    }
    // A few outcomes pinned by value, so a change that breaks both sides alike is still seen.
    const auto at = [&](const char* src) { return Value::adopting(vm, vm.runSource(std::string(src) + "\n")); };
    CHECK(outcomeOf(vm, [&] { return at("9223372036854775807") + at("1"); }) ==
          "error:integer overflow: 9223372036854775807 + 1 is out of the Integer range (use int.BigInt for exact, "
          "bits for wrapping arithmetic)");
    CHECK(outcomeOf(vm, [&] { return at("-0.0") + at("0.0"); }) == "Float:0.0");
    CHECK(outcomeOf(vm, [&] { return at("[1]") + at("[2]"); }) == "List:[1, 2]");
    CHECK(outcomeOf(vm, [&] { return at("Set([1, 2])") - at("Set([2])"); }) == "Set:{1}");
    CHECK(outcomeOf(vm, [&] { return Value(vm, at("Set([1])") < at("Set([1, 2])")); }) == "Bool:True");
    CHECK(outcomeOf(vm, [&] { return at("7").floordiv(at("-2")); }) == "Integer:-4");
}

// Seeded random Integers and Floats (both near the limits and small), through the arithmetic and comparisons.
void randomNumbersMatchCompiledKirito() {
    KiritoVM vm;
    std::mt19937_64 rng(20261222);
    const auto randomInt = [&rng]() -> int64_t {
        switch (rng() % 4) {
            case 0: return static_cast<int64_t>(rng() % 2001) - 1000;
            case 1: return static_cast<int64_t>(rng());                                  // anywhere in int64
            case 2: return std::numeric_limits<int64_t>::max() - static_cast<int64_t>(rng() % 3);
            default: return std::numeric_limits<int64_t>::min() + static_cast<int64_t>(rng() % 3);
        }
    };
    const auto randomFloat = [&rng]() -> double {
        std::uniform_real_distribution<double> u(-1e3, 1e3);
        return rng() % 2 ? u(rng) : static_cast<double>(static_cast<int64_t>(rng() % 21) - 10);
    };
    std::vector<BinaryCase> cases = binaryCases(vm);
    cases.resize(13);   // the arithmetic and the comparisons; `in` needs a container
    std::vector<Value> compiled;
    for (const BinaryCase& c : cases)
        compiled.push_back(Value::adopting(vm, vm.runSource(std::string("Function(a, b): return ") + c.kirito + "\n")));
    int mismatches = 0;
    for (int trial = 0; trial < 3000; ++trial) {
        const int shape = trial % 4;   // Integer-Integer, Integer-Float, Float-Integer, Float-Float
        const Value a = shape < 2 ? Value(vm, randomInt()) : Value(vm, randomFloat());
        const Value b = shape % 2 == 0 ? Value(vm, randomInt() % (trial % 5 == 0 ? 70 : INT64_MAX)) : Value(vm, randomFloat());
        for (std::size_t k = 0; k < cases.size(); ++k) {
            const std::string want = outcomeOf(vm, [&] { return compiled[k].call({a, b}); });
            const std::string got = outcomeOf(vm, [&] { return cases[k].viaApi(a, b); });
            if (got != want && ++mismatches <= 5)
                std::fprintf(stderr, "  %s with a = %s, b = %s: Kirito %s, C++ %s\n", cases[k].kirito, a.str().c_str(),
                             b.str().c_str(), want.c_str(), got.c_str());
            CHECK(got == want);
        }
    }
}

// The same grid under a collection at every allocation: every operand is a fresh, non-interned value and every
// result must survive the next allocation (both sides root theirs).
void operatorsUnderGcPressure() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    const Value add = Value::adopting(vm, vm.runSource("Function(a, b): return a + b\n"));
    for (int i = 0; i < 40; ++i) {
        const Value a(vm, "s" + std::to_string(i) + "\xc3\xa9");
        const Value b = List(vm, {1000 + i, "t"});
        const Value l = List(vm, {a});
        const Value viaApi = l + b, viaKirito = add.call({l, b});
        vm.collectGarbage();
        CHECK(viaApi.str() == viaKirito.str() && viaApi.str() == "['s" + std::to_string(i) + "\xc3\xa9', " +
                                                                     std::to_string(1000 + i) + ", 't']");
        CHECK((a + a).asStringRef() == a.asStringRef() + a.asStringRef());
    }
    vm.setGcThreshold(100000);
}

// arena().requireLive(h, op) returns a live handle unchanged and throws `<op>: the Handle is empty or stale` for the
// empty handle, for a collected one, and for a slot reused by a newer object; it is const.
void requireLiveDirectly() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    const ObjectArena& arena = vm.arena();
    const Value live(vm, "live value");
    CHECK(arena.requireLive(live, "myop") == live.handle());
    CHECK(arena.requireLive(vm.none(), "x") == vm.none() && arena.requireLive(vm.global(), "x") == vm.global());
    CHECK_THROWS_MSG(arena.requireLive(Handle{}, "myop"), "myop: the Handle is empty or stale");
    CHECK_THROWS_MSG(arena.requireLive(Handle{}, ""), ": the Handle is empty or stale");
    Handle stale = vm.makeString("collected");
    vm.makeString("churn");                         // collects the unrooted String
    CHECK(!arena.holds(stale));
    CHECK_THROWS_MSG(arena.requireLive(stale, "List::push"), "List::push: the Handle is empty or stale");
    // A slot taken again by a newer object: the old handle names the same slot with an older generation.
    Handle reused{};
    for (int i = 0; i < 100000 && reused == Handle{}; ++i) {
        Handle fresh = vm.makeString("fresh " + std::to_string(i));
        if (fresh.slot == stale.slot) reused = fresh;
        else vm.makeString("churn");
    }
    if (reused != Handle{}) {
        CHECK(reused.generation != stale.generation);
        CHECK(arena.requireLive(reused, "op") == reused);
        CHECK_THROWS_MSG(arena.requireLive(stale, "op"), "op: the Handle is empty or stale");
    }
    // A generation past the live one (a forged handle) is refused too.
    const Handle forged{live.handle().slot, live.handle().generation + 1};
    CHECK_THROWS_MSG(arena.requireLive(forged, "op"), "op: the Handle is empty or stale");
    vm.setGcThreshold(100000);
}

// The deepest call a VM allows by default is kDefaultMaxCallDepth (1000, or 350 in a sanitizer build), read by a
// native called at each level (the native itself adds no level); the dispatcher's setMaxCallDepth(0) means that same
// default.
std::size_t deepestCall(KiritoVM& vm) {
    auto deepest = std::make_shared<std::size_t>(0);
    vm.registerGlobal("depthprobe", vm.alloc(std::make_unique<NativeFunction>(
        "depthprobe", [deepest](KiritoVM& v, std::span<const Handle>) -> Handle {
            *deepest = std::max(*deepest, v.callDepth());
            return v.none();
        })));
    CHECK_THROWS_MSG(vm.runSource("var r = Function(n):\n    depthprobe()\n    return r(n + 1)\nr(0)\n"),
                     "maximum recursion depth exceeded");
    CHECK(vm.callDepth() == 0);
    return *deepest;
}

void defaultCallDepth() {
#if defined(KIRITO_SANITIZER_BUILD)
    CHECK(KiritoVM::kDefaultMaxCallDepth == 350);
#else
    CHECK(KiritoVM::kDefaultMaxCallDepth == 1000);
#endif
    {
        KiritoVM vm;
        CHECK(deepestCall(vm) == KiritoVM::kDefaultMaxCallDepth);
        vm.setMaxCallDepth(37);
        CHECK(deepestCall(vm) == 37);
        vm.setMaxCallDepth(1);
        CHECK(deepestCall(vm) == 1);     // a native call is no level of its own (CallGuard is how a native adds one)
        CHECK_THROWS_MSG(vm.setMaxCallDepth(0), "setMaxCallDepth: the limit must be at least 1, got 0");
        CHECK(deepestCall(vm) == 1);     // the refused 0 kept the limit of 1
    }
    {
        KiritoDispatcher d;
        d.setMaxCallDepth(12);
        CHECK(deepestCall(d.mainVM()) == 12);
        d.setMaxCallDepth(0);            // 0: the VM default
        CHECK(deepestCall(d.mainVM()) == KiritoVM::kDefaultMaxCallDepth);
    }
}

// A native type that records which protocol slot each piece of syntax reaches, and with what.
struct Probe : NativeClass<Probe> {
    static constexpr const char* kTypeName = "Probe";
    std::string* log;
    explicit Probe(std::string* l) : log(l) {}

    static std::string opText(BinOp op) {
        switch (op) {
            case BinOp::Add: return "+";       case BinOp::Sub: return "-";      case BinOp::Mul: return "*";
            case BinOp::Div: return "/";       case BinOp::FloorDiv: return "//"; case BinOp::Mod: return "%";
            case BinOp::Pow: return "**";      case BinOp::Eq: return "==";      case BinOp::Ne: return "!=";
            case BinOp::Lt: return "<";        case BinOp::Le: return "<=";      case BinOp::Gt: return ">";
            case BinOp::Ge: return ">=";       case BinOp::In: return "in";      case BinOp::NotIn: return "not in";
        }
        return "?";
    }
    static std::string keyText(KiritoVM& vm, Handle h) {
        const ValueKind k = vm.arena().deref(h).kind();
        if (k == ValueKind::Slice || k == ValueKind::Ellipsis) return vm.arena().deref(h).typeName();
        return vm.stringify(h);
    }
    void note(std::string s) const { *log += (log->empty() ? "" : ";") + s; }

    bool truthy() const override { note("truthy"); return false; }
    Handle binary(KiritoVM& vm, BinOp op, Handle, Handle rhs) override {
        note("binary " + opText(op) + " " + vm.stringify(rhs));
        return vm.makeString("from binary");
    }
    Handle unary(KiritoVM& vm, UnOp op, Handle) override {
        note(op == UnOp::Neg ? "unary -" : "unary not");
        return vm.makeString("from unary");
    }
    bool contains(KiritoVM& vm, Handle value) override { note("contains " + vm.stringify(value)); return true; }
    Handle call(KiritoVM& vm, std::span<const Handle> args) override {
        std::string s = "call";
        for (Handle a : args) s += " " + vm.stringify(a);
        note(s);
        return vm.makeString("from call");
    }
    Handle callKw(KiritoVM& vm, std::span<const Handle> args, std::span<const NamedArg> named) override {
        if (named.empty()) return call(vm, args);
        std::string s = "callKw";
        for (Handle a : args) s += " " + vm.stringify(a);
        for (const NamedArg& n : named) s += " " + n.name + "=" + vm.stringify(n.value);
        note(s);
        return vm.makeString("from callKw");
    }
    Handle getAttr(KiritoVM& vm, Handle, std::string_view name) override {
        note("getAttr " + std::string(name));
        return vm.makeString("from getAttr");
    }
    void setAttr(KiritoVM& vm, std::string_view name, Handle value) override {
        note("setAttr " + std::string(name) + " " + vm.stringify(value));
    }
    Handle getItem(KiritoVM& vm, std::span<const Handle> keys) override {
        std::string s = "getItem";
        for (Handle k : keys) s += " " + keyText(vm, k);
        note(s);
        return vm.makeString("from getItem");
    }
    void setItem(KiritoVM& vm, std::span<const Handle> keys, Handle value) override {
        std::string s = "setItem";
        for (Handle k : keys) s += " " + keyText(vm, k);
        note(s + " = " + vm.stringify(value));
    }
    Handle slice(KiritoVM& vm, Handle start, Handle stop, Handle step) override {
        note("slice " + vm.stringify(start) + " " + vm.stringify(stop) + " " + vm.stringify(step));
        return vm.makeString("from slice");
    }
    std::optional<int64_t> length(KiritoVM& vm) override { note("length"); (void)vm; return 3; }
};

void protocolSlotRouting() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    std::string log;
    vm.registerGlobal("probe", vm.alloc(std::make_unique<NativeFunction>(
        "probe", [&log](KiritoVM& v, std::span<const Handle>) -> Handle { return v.alloc(std::make_unique<Probe>(&log)); })));
    struct Row { const char* syntax; const char* slots; const char* result; };
    const Row rows[] = {
        {"p + 1000", "binary + 1000", "from binary"},
        {"p - \"x\"", "binary - x", "from binary"},
        {"p * p", "binary * <Probe>", "from binary"},
        {"p / 2.5", "binary / 2.5", "from binary"},
        {"p // 2", "binary // 2", "from binary"},
        {"p % 2", "binary % 2", "from binary"},
        {"p ** 2", "binary ** 2", "from binary"},
        {"p < 1", "binary < 1", "from binary"},
        {"p <= 1", "binary <= 1", "from binary"},
        {"p > 1", "binary > 1", "from binary"},
        {"p >= 1", "binary >= 1", "from binary"},
        {"-p", "unary -", "from unary"},
        {"not p", "truthy", "True"},
        {"Bool(p)", "truthy", "False"},
        {"1 if p else 2", "truthy", "2"},
        {"1000 in p", "contains 1000", "True"},
        {"1000 not in p", "contains 1000", "False"},
        {"p(1, \"a\")", "call 1 a", "from call"},
        {"p()", "call", "from call"},
        {"p(1, k = 2)", "callKw 1 k=2", "from callKw"},
        {"p.field", "getAttr field", "from getAttr"},
        {"p.field = 5000\np", "setAttr field 5000", "<Probe>"},
        {"p[7]", "getItem 7", "from getItem"},
        {"p[1, 2]", "getItem 1 2", "from getItem"},
        {"p[1, 2:3]", "getItem 1 Slice", "from getItem"},
        {"p[...]", "getItem Ellipsis", "from getItem"},
        {"p[1:2]", "slice 1 2 None", "from slice"},
        {"p[::3]", "slice None None 3", "from slice"},
        {"p[:]", "slice None None None", "from slice"},
        {"p[0] = 9000\np", "setItem 0 = 9000", "<Probe>"},
        {"p[1:2] = 9\np", "setItem Slice = 9", "<Probe>"},
        {"p[1, 2] = 9\np", "setItem 1 2 = 9", "<Probe>"},
        {"len(p)", "length", "3"},
        // == and != are equals (identity by default): no slot is reached, and nothing throws for a foreign type.
        {"p == p", "", "True"},
        {"p != p", "", "False"},
        {"p == 1", "", "False"},
        {"[p] == [p]", "", "True"},
    };
    for (const Row& row : rows) {
        log.clear();
        const std::string got = outcomeOf(vm, [&] {
            return Value::adopting(vm, vm.runSource(std::string("var p = probe()\n") + row.syntax + "\n"));
        });
        if (log != row.slots || got.substr(got.find(':') + 1) != row.result)
            std::fprintf(stderr, "  %s: slots '%s', result %s\n", row.syntax, log.c_str(), got.c_str());
        CHECK(log == row.slots);
        CHECK(got.substr(got.find(':') + 1) == row.result);
    }
    // There is no reflected form: an operator with the Probe on the right reaches no slot of it.
    log.clear();
    CHECK_THROWS_MSG(vm.runSource("3 * probe()\n"), "type 'Integer' does not support the binary operator '*' with 'Probe'");
    CHECK(log.empty());
    vm.setGcThreshold(100000);
}

}  // namespace

int main() {
    operatorsMatchCompiledKirito();
    randomNumbersMatchCompiledKirito();
    operatorsUnderGcPressure();
    requireLiveDirectly();
    defaultCallDepth();
    protocolSlotRouting();
    return RUN_TESTS();
}
