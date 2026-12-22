// embed_calc.cpp — an extensible RPN calculator. The stack, tokenizer, and dispatch loop live in
// C++; every OPERATOR is a Kirito Function(stack : List) (returning any type) that pops what it wants + pushes
// its result. Users can register new operators from Kirito source at runtime — including ones
// that call BACK into C++ helpers (e.g. `sqrt`, `abs`) exposed via a native module.
//
// Flow per token: C++ (scan) → C++ (dispatch by name) → Kirito (operator body) → C++ (push result).
// Verifies a battery of expressions plus adversarial cases (unknown operator, stack underflow,
// operator that throws, wrong-typed operand).

#include <array>
#include <cmath>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// Split a String into whitespace-separated tokens.
static std::vector<std::string> tokenize(const std::string& src) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < src.size()) {
        while (i < src.size() && std::isspace(static_cast<unsigned char>(src[i]))) ++i;
        std::size_t j = i;
        while (j < src.size() && !std::isspace(static_cast<unsigned char>(src[j]))) ++j;
        if (j > i) out.emplace_back(src.substr(i, j - i));
        i = j;
    }
    return out;
}

// A token that looks like a number goes onto the stack as-is; otherwise it dispatches to the
// operator table. Returns the top of the stack at the end.
class Calc {
public:
    explicit Calc(KiritoVM& vm) : vm_(vm) {}

    // Register a Kirito operator: name -> Function(stack : List) (returning any type). The table
    // outlives every call, so it PINS each Function (a bare Handle in a map is not a GC root).
    void registerOp(const std::string& name, Handle fn) { ops_.insert_or_assign(name, PinnedHandle(vm_, fn)); }

    // Run one RPN expression. Returns the final top-of-stack.
    Value run(const std::string& src) {
        // The "stack" is a Kirito List — operators can push and pop with the built-in list methods.
        // The List wrapper made it, so the wrapper roots it for the whole run.
        List stack(vm_);
        for (const auto& tok : tokenize(src)) {
            if (isNumber(tok)) {
                // List::push records the store for the GC (the write barrier) — appending to the raw
                // ListVal::elems would not, and an old stack would then lose its young numbers.
                if (isFloatToken(tok)) stack.push(Value(vm_, std::stod(tok)));
                else                   stack.push(Value(vm_, static_cast<int64_t>(std::stoll(tok))));
                continue;
            }
            auto it = ops_.find(tok);
            if (it == ops_.end())
                throw KiritoError("calc: unknown operator '" + tok + "'");
            std::array<Handle, 1> args{stack.handle()};
            // The operator mutates the stack in place; its (fresh, unrooted) return value is unused.
            (void)vm_.arena().deref(it->second).call(vm_, args);
        }
        if (stack.len() == 0)
            throw KiritoError("calc: empty stack at end of expression");
        return stack.at(-1);   // Value::at roots its result: it outlives `stack`
    }

private:
    static bool isFloatToken(const std::string& t) {
        return t.find('.') != std::string::npos || t.find('e') != std::string::npos || t.find('E') != std::string::npos;
    }
    static bool isNumber(const std::string& t) {
        if (t.empty()) return false;
        std::size_t i = 0;
        if (t[i] == '-' || t[i] == '+') ++i;
        if (i == t.size()) return false;
        bool sawDigit = false, sawDot = false, sawE = false;
        for (; i < t.size(); ++i) {
            char c = t[i];
            if (c >= '0' && c <= '9') sawDigit = true;
            else if (c == '.' && !sawDot && !sawE) sawDot = true;
            else if ((c == 'e' || c == 'E') && !sawE) sawE = true;
            else if ((c == '+' || c == '-') && sawE && (t[i - 1] == 'e' || t[i - 1] == 'E')) { /* ok */ }
            else return false;
        }
        return sawDigit;
    }

    KiritoVM& vm_;
    std::unordered_map<std::string, PinnedHandle> ops_;
};

// A tiny native module the Kirito operators can call for numeric helpers. Shows the round-trip
// C++ → Kirito (operator) → C++ (helper) → Kirito (compute) → C++ (push).
struct CalcModule : NativeModule {
    std::string name() const override { return "calc"; }
    void setup(ModuleBuilder& m) override {
        m.fn("abs", {{"x", "Number"}}, "Float",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "abs");
                 double d = args.at(0).asFloat("x");
                 return Value(vm, d < 0.0 ? -d : d);
             });
    }
};

// The payload of the Kirito `throw <value>` that f() raises. A Kirito throw reaches C++ as a
// KiritoThrow whose what() is a fixed label, so the thrown value is read from t.value (pinned
// first, as the docs require before anything allocates).
template <class F>
static std::string thrownPayload(KiritoVM& vm, F&& f) {
    try {
        f();
    } catch (const KiritoError& e) {
        return std::string("KiritoError: ") + e.what();
    } catch (const KiritoThrow& t) {
        PinnedHandle payload(vm, t.value);
        return payload.value().str();
    }
    return "<no throw>";
}

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    vm.install<CalcModule>();
    Calc c(vm);

    // runSource hands back a fresh, unrooted handle; adopt it so it survives until registerOp pins it.
    auto compile = [&](const char* src) { return Value::adopting(vm, vm.runSource(src)); };
    // A helper for the arithmetic ops: pops b then a, pushes a OP b. Kirito has no `;` — split
    // multi-statement bodies over multiple lines.
    auto mkArith = [&](const char* op) {
        std::string src = "Function(s):\n    var b = s.pop()\n    var a = s.pop()\n    s.append(a " + std::string(op) + " b)\n";
        return compile(src.c_str());
    };
    c.registerOp("+", mkArith("+"));
    c.registerOp("-", mkArith("-"));
    c.registerOp("*", mkArith("*"));
    c.registerOp("/", mkArith("/"));
    c.registerOp("neg", compile("Function(s):\n    var x = s.pop()\n    s.append(0 - x)\n"));
    c.registerOp("dup", compile("Function(s):\n    s.append(s[-1])\n"));
    c.registerOp("swap", compile(R"KI(
Function(s):
    var b = s.pop()
    var a = s.pop()
    s.append(b)
    s.append(a)
)KI"));
    c.registerOp("abs", compile(R"KI(
var calc = import("calc")
Function(s):
    var x = s.pop()
    s.append(calc.abs(x))
)KI"));

    // ---- basic arithmetic ----
    CHECK(c.run("3 4 +").asInt("") == 7);
    CHECK(c.run("10 2 -").asInt("") == 8);
    CHECK(c.run("6 7 *").asInt("") == 42);
    // ---- true division: `/` yields Float ----
    {
        Value r = c.run("15 2 /");
        CHECK(r.isFloat());
        CHECK(std::abs(r.asFloat("") - 7.5) < 1e-9);
    }
    // ---- multi-token, longer expression ----
    CHECK(c.run("3 4 + 2 *").asInt("") == 14);        // (3+4)*2 = 14
    CHECK(c.run("100 5 4 * -").asInt("") == 80);      // 100 - (5*4) = 80
    // ---- Float literals + calc.abs (calls back into C++) ----
    {
        Value r = c.run("-3.5 abs");
        CHECK(r.isFloat());
        CHECK(std::abs(r.asFloat("") - 3.5) < 1e-9);
    }
    // ---- Kirito-side stack manipulation: dup, swap, neg ----
    CHECK(c.run("5 dup +").asInt("") == 10);
    CHECK(c.run("1 2 swap -").asInt("") == 1);
    CHECK(c.run("7 neg").asInt("") == -7);
    // ---- operands outside -256..256 are boxed (not interned): the stack must keep them alive ----
    CHECK(c.run("1000000 2000000 + 3 *").asInt("") == 9000000);
    CHECK(c.run("123456789 dup -").asInt("") == 0);
    {
        Value r = c.run("1e3 2.5 *");             // exponent literal → Float
        CHECK(r.isFloat());
        CHECK(r.asFloat("") == 2500.0);
    }

    // ---- register a NEW operator at runtime + use it: `sq` = a * a
    c.registerOp("sq", compile("Function(s):\n    var x = s.pop()\n    s.append(x * x)\n"));
    CHECK(c.run("6 sq").asInt("") == 36);
    CHECK(c.run("3 sq 4 sq +").asInt("") == 25);   // 3² + 4² = 25

    // ---- adversarial: unknown operator + stack underflow + operator that throws ----
    CHECK_THROWS_MSG(c.run("3 4 bogus"), "calc: unknown operator 'bogus'");
    CHECK_THROWS_MSG(c.run("3 4 3x"), "calc: unknown operator '3x'");   // not a number, so an operator name
    CHECK_THROWS_MSG(c.run("+"), "pop from empty List");               // stack underflow: no operand
    CHECK_THROWS_MSG(c.run("5 +"), "pop from empty List");             // ... and one operand short
    CHECK_THROWS_MSG(c.run("1 2 /").asStringRef("result"), "result expected String, got 'Float'");
    CHECK_THROWS_MSG(c.run(""), "calc: empty stack at end of expression");
    CHECK_THROWS_MSG(c.run("   "), "calc: empty stack at end of expression");
    // An operator that throws inside its Kirito body surfaces as a KiritoThrow carrying the value.
    c.registerOp("boom", compile("Function(s): throw \"kaboom\"\n"));
    CHECK(thrownPayload(vm, [&] { c.run("1 2 boom"); }) == "kaboom");

    // ---- wrong-typed operand: adding a String to an Integer ----
    c.registerOp("push_hi", compile("Function(s): s.append(\"hi\")\n"));
    CHECK_THROWS_MSG(c.run("1 push_hi +"), "type 'Integer' does not support the binary operator '+' with 'String'");

    // ---- re-registering a name replaces the operator (and releases the old pin) ----
    c.registerOp("sq", compile("Function(s):\n    var x = s.pop()\n    s.append(x * x * x)\n"));
    CHECK(c.run("1000 sq").asInt("") == 1000000000);

    return RUN_TESTS();
}
