// Function inlining (compile-time, hygienic) — v1: capture-free single-return flat lambdas.
// The load-bearing guarantee is "inlining changes SPEED, not RESULTS": every program must produce a
// byte-identical value (and identical thrown-error text) with the inline transform ON vs. OFF. This TU
// is the differential harness for that, plus targeted hygiene / side-effect-once / firing checks.
#include <initializer_list>
#include <iterator>
#include <cstdio>
#include <functional>
#include <random>
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// Run `src` in a fresh stdlib VM; return stringified result, or "ERR:<msg>" if it threw.
static std::string run1(bool inlining, const std::string& src) {
    KiritoVM vm;
    vm.installStandardLibrary();
    vm.setInliningEnabled(inlining);
    try { return vm.stringify(vm.runSource(src)); }
    catch (const KiritoError& e) { return std::string("ERR:") + e.what(); }
    catch (const std::exception& e) { return std::string("STD:") + e.what(); }
}
// The core invariant: identical result with inlining on and off.
static bool same(const std::string& src) { return run1(true, src) == run1(false, src); }
// Result with inlining ON (to also pin the actual value, not just on==off).
static std::string on(const std::string& src) { return run1(true, src); }

int main() {
    // ---- differential battery: on == off for every shape (inlinable AND non-inlinable) ----
    // v1 inlining fires only for a directly-called capture-free single-return flat lambda inside a
    // function; every OTHER shape must still be identical because both take the normal call path.
    const char* battery[] = {
        // inlinable (fires): direct-literal call inside a function
        "var f = Function():\n return (Function(x): return x * x)(6)\nf()",
        // multiple param references — arg evaluated once, read twice
        "var f = Function():\n return (Function(x): return x + x + x)(7)\nf()",
        // nested inline: a body that itself directly-calls another inlinable literal
        "var f = Function():\n return (Function(x): return (Function(z): return z + 1)(x) * 2)(10)\nf()",
        // body references a builtin (capture-free: free var is a global)
        "var f = Function():\n return (Function(s): return len(s) + 1)(\"abcd\")\nf()",
        // conditional expression body
        "var f = Function():\n return (Function(n): return \"even\" if n % 2 == 0 else \"odd\")(9)\nf()",
        // NOT inlinable (annotated) — still equal (both normal-call)
        "var f = Function():\n return (Function(x : Integer) -> Integer: return x + 1)(4)\nf()",
        // NOT inlinable (multi-statement body) — still equal
        "var f = Function():\n var g = Function(x):\n  var y = x + 1\n  return y * 2\n return g(5)\nf()",
        // NOT inlinable (capturing lambda) — still equal (normal closure)
        "var f = Function():\n var base = 100\n return (Function(x): return x + base)(5)\nf()",
        // NOT inlinable (module scope, slots disabled) — still equal
        "(Function(x): return x * 3)(11)",
        // a thrown error is identical text on/off
        "var f = Function():\n return (Function(x): return x / 0)(1)\nf()",
        "var f = Function():\n return (Function(x): return [1, 2][x])(9)\nf()",  // index OOB throws
        // module-scope inline (B fires at top level too via hidden bindings)
        "(Function(x): return x * 4 + 1)(9)",
        // Part C: fused `for x in map/filter(lambda, src)` — both eager and inside a function
        "var out = []\nfor x in map(Function(v): return v * v, range(6)):\n out.append(x)\nout",
        "var out = []\nfor x in filter(Function(v): return v % 3 == 0, range(12)):\n out.append(x)\nout",
        "var f = Function(xs):\n var s = 0\n for x in map(Function(v): return v + 1, xs):\n  s = s + x\n return s\nf([1, 2, 3])",
        // Part C with break/continue in the fused body
        "var out = []\nfor x in map(Function(v): return v, range(10)):\n if x == 2:\n  continue\n if x == 5:\n  break\n out.append(x)\nout",
        // Part C not lowered (callback captures) — still equal via the normal combinator
        "var k = 10\nvar out = []\nfor x in map(Function(v): return v + k, [1, 2]):\n out.append(x)\nout",
        // Part C not lowered (callback is a bound name, not a literal) — still equal
        "var sq = Function(v): return v * v\nvar out = []\nfor x in map(sq, [3, 4]):\n out.append(x)\nout",
        // const-bound-local: a `var f = <lambda>` called by name inlines (fires); result identical
        "var sq = Function(x): return x * x\nvar t = 0\nfor i in range(5):\n t = t + sq(i)\nt",
        "var f = Function():\n var sq = Function(x): return x * x\n return sq(6) + sq(7)\nf()",
        // reassigned binding -> NOT tracked (mutable), still equal
        "var g = Function(x): return x + 1\ng = Function(x): return x + 100\ng(5)",
        // recursive const -> NOT inlined (references itself: a non-global free var), still equal
        "var fac = Function(n): return 1 if n <= 1 else n * fac(n - 1)\nfac(6)",
        // REGRESSION: a const helper using a builtin name that is SHADOWED by a lexical var must NOT be
        // mis-inlined (the shadow resolves to a LoadVar, not a global) — this once tripped a bad LoadVar.
        "var f = Function():\n var len = Function(x): return 999\n var use = Function(s): return len(s)\n return use(\"ab\")\nf()",
    };
    for (const char* s : battery) CHECK(same(s));

    // ---- pin actual values (inlining ON) ----
    CHECK(on("var f = Function():\n return (Function(x): return x * x)(6)\nf()") == "36");
    CHECK(on("var f = Function():\n return (Function(x): return x + x + x)(7)\nf()") == "21");
    CHECK(on("var f = Function():\n return (Function(x): return (Function(z): return z + 1)(x) * 2)(10)\nf()") == "22");
    CHECK(on("var f = Function():\n return (Function(s): return len(s) + 1)(\"abcd\")\nf()") == "5");
    // Part C: fused map/filter produce the exact expected sequence
    CHECK(on("var out = []\nfor x in map(Function(v): return v * v, range(6)):\n out.append(x)\nout")
          == "[0, 1, 4, 9, 16, 25]");
    CHECK(on("var out = []\nfor x in filter(Function(v): return v % 3 == 0, range(12)):\n out.append(x)\nout")
          == "[0, 3, 6, 9]");
    CHECK(on("var out = []\nfor x in map(Function(v): return v, range(10)):\n if x == 2:\n  continue\n"
             " if x == 5:\n  break\n out.append(x)\nout") == "[0, 1, 3, 4]");
    // const-bound-local inlined helper produces the right value
    CHECK(on("var sq = Function(x): return x * x\nvar t = 0\nfor i in range(5):\n t = t + sq(i)\nt") == "30");
    CHECK(on("var fac = Function(n): return 1 if n <= 1 else n * fac(n - 1)\nfac(6)") == "720");

    // ---- hygiene: an inlined body's param must NOT see a caller local of the same name, and the
    //      caller's binding must be untouched ("fake shadowing" resolves to distinct slots) ----
    CHECK(on("var f = Function():\n var y = 100\n var r = (Function(y): return y + 1)(7)\n return [r, y]\nf()")
          == "[8, 100]");
    CHECK(same("var f = Function():\n var y = 100\n var r = (Function(y): return y + 1)(7)\n return [r, y]\nf()"));
    // two sibling inlines in one function with same-named internals do not cross-reference
    CHECK(on("var f = Function():\n var a = (Function(x): return x + 1)(10)\n"
             " var b = (Function(x): return x + 2)(20)\n return [a, b]\nf()") == "[11, 22]");

    // ---- side-effect-once: the argument expression is evaluated exactly once even when the param is
    //      read many times (and once even when the param is unused) ----
    CHECK(on("var log = []\n"
             "var bump = Function():\n log.append(1)\n return 3\n"
             "var f = Function():\n return (Function(x): return x + x + x)(bump())\n"
             "var r = f()\n[r, len(log)]") == "[9, 1]");
    CHECK(on("var log = []\n"
             "var bump = Function():\n log.append(1)\n return 3\n"
             "var f = Function():\n return (Function(x): return 42)(bump())\n"   // param unused
             "var r = f()\n[r, len(log)]") == "[42, 1]");

    // ---- property/fuzz: randomly assemble small programs mixing inlinable literals, const-bound-local
    //      helpers, map/filter fusion, captures, shadowing, and non-inlinable shapes; assert inline
    //      ON == OFF for every one. Seeded for reproducibility. This is the deep guard on "speed, not
    //      results" — it exercises far more shapes (and their interactions) than the fixed battery. ----
    {
        std::mt19937 rng(0xC0FFEE);
        auto pick = [&](std::initializer_list<const char*> xs) {
            auto it = xs.begin(); std::advance(it, rng() % xs.size()); return std::string(*it);
        };
        int mismatches = 0;
        for (int iter = 0; iter < 400; ++iter) {
            // a random pure expression over the loop variable `e` and a captured `base`
            std::string expr = pick({"e", "e * e", "e + base", "e - 1", "e * 2 + base", "len(String(e))",
                                     "e % 3", "(e + base) * 2", "e * e - base"});
            std::string pred = pick({"e % 2 == 0", "e > base", "e < 5", "e != 3", "e >= 0"});
            std::string src = "var base = " + std::to_string(static_cast<int>(rng() % 7)) + "\n";
            int shape = static_cast<int>(rng() % 7);
            if (shape == 0)        // direct-literal call inside a function
                src += "var f = Function():\n return (Function(e): return " + expr + ")(" +
                       std::to_string(static_cast<int>(rng() % 9)) + ")\nf()";
            else if (shape == 1)   // const-bound-local helper called in a loop
                src += "var h = Function(e): return " + expr + "\nvar t = 0\nfor i in range(6):\n"
                       " t = t + h(i)\nt";
            else if (shape == 2)   // fused map over a range
                src += "var out = []\nfor x in map(Function(e): return " + expr + ", range(6)):\n"
                       " out.append(x)\nout";
            else if (shape == 3)   // fused filter over a range
                src += "var out = []\nfor x in filter(Function(e): return " + pred + ", range(8)):\n"
                       " out.append(x)\nout";
            else if (shape == 4)   // map whose callback captures `base` (not fused) — still must agree
                src += "var out = []\nfor x in map(Function(e): return e + base, range(5)):\n"
                       " out.append(x)\nout";
            else if (shape == 5)   // nested: fused map with a directly-inlined sub-call in the body
                src += "var out = []\nfor x in map(Function(e): return (Function(z): return z + 1)(e), range(5)):\n"
                       " out.append(x)\nout";
            else                   // TRICKY: the loop body MUTATES the captured var — auto-lift must
                                   // read the capture per element (closure-by-reference), not once
                src += "var out = []\nfor x in map(Function(e): return " + expr + ", range(5)):\n"
                       " base = base + 1\n out.append(x)\nout";
            if (run1(true, src) != run1(false, src)) ++mismatches;
        }
        CHECK(mismatches == 0);
    }

    // ---- name-collision fuzz: helpers, parameters, locals and loop variables all draw their names from
    //      ONE three-letter pool, so nearly every program has an inlined body whose name hides a helper of
    //      the enclosing scope. The generators above never reuse a name, which is how the inliner once
    //      shipped calling the helper instead of the parameter. ----
    {
        std::mt19937 rng(0xB1);
        auto below = [&](std::size_t n) { return static_cast<std::size_t>(rng() % n); };
        const std::string pool[] = {"a", "b", "c"};
        const std::string bodies[] = {"x + 1", "x * 2", "0 - x", "x * x"};
        int mismatches = 0, completed = 0;
        for (int iter = 0; iter < 600; ++iter) {
            std::string src;
            for (const auto& name : pool)
                src += "var " + name + " = " + (below(3) ? "Function" : "InlineFunction") + "(x): return " +
                       bodies[below(4)] + "\n";
            const std::string fn = pool[below(3)], val = pool[below(3)], other = pool[below(3)];
            const std::string param = fn == val ? "v" : val;
            const std::string expr = below(2) ? fn + "(" + param + ")" : fn + "(" + other + "(" + param + "))";
            const std::string arg = pool[below(3)], n = std::to_string(below(9));
            const std::string kind = below(2) ? "Function" : "InlineFunction";
            switch (below(5)) {
                case 0: src += "var go = " + kind + "(" + fn + ", " + param + "): return " + expr + "\n[go(" +
                               arg + ", " + n + "), " + arg + "(3)]"; break;
                case 1: src += "var go = InlineFunction(" + param + "):\n var " + fn + " = " +
                               (below(2) ? "String" : "abs") + "\n return " + fn + "(" + param + ")\n[go(" + n +
                               "), " + fn + "(3)]"; break;
                case 2: src += "var out = []\nfor r in map(Function(" + fn + "): return " + fn + "(" + n + "), [" +
                               arg + ", " + other + "]):\n out.append(r)\nout"; break;
                case 3: src += "var go = " + kind + "(" + fn + ", " + param + "): return " + expr +
                               "\nvar up = " + kind + "(" + fn + ", v): return go(" + fn + ", " + other +
                               "(v))\n[up(" + arg + ", " + n + ")]"; break;
                default: src += "var go = Function():\n var " + fn + " = Function(x): return x - 7\n"
                               " var inner = " + kind + "(" + arg + ", v): return " + arg + "(v) + " + fn +
                               "(v)\n return inner(" + other + ", " + n + ")\ngo()"; break;
            }
            const std::string inlined = run1(true, src);
            if (inlined != run1(false, src)) {
                if (++mismatches == 1) std::printf("first collision mismatch:\n%s\n", src.c_str());
            }
            if (inlined.rfind("ERR:", 0) != 0) ++completed;
        }
        CHECK(mismatches == 0);
        CHECK(completed > 400);   // most programs must actually run, or the comparison proves nothing
    }

    // ---- control-flow fuzz: random nestings of loops, try/catch/finally, with and switch, whose exits
    //      (return / break / continue / throw) cross each other at random inside one InlineFunction body,
    //      called mid-expression from inside the caller's own loops. The log records every cleanup. `f` must
    //      be declared in the scope that calls it: a call from any other function is never spliced.
    //      A defect shared by both modes shows against a third run, whose `for` loops are written as `while`
    //      loops: those keep no cursor on the operand stack. A loop that cannot end runs into the log limit. ----
    {
        std::mt19937 rng;
        auto below = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
        int fresh = 0;
        bool loopsAsWhile = false;
        const auto loopHead = [&](const std::string& pad, const std::string& v) {
            const std::string limit = pad + " if len(log) > 3000:\n" + pad + "  throw \"runaway\"\n" + pad + " log.append(" + v + ")\n";
            if (!loopsAsWhile) return pad + "for " + v + " in [1, 2, 3]:\n" + limit;
            return pad + "var n" + v + " = 0\n" + pad + "while n" + v + " < 3:\n" + pad + " n" + v + " = n" + v + " + 1\n" +
                   pad + " var " + v + " = n" + v + "\n" + limit;
        };
        std::function<std::string(int, int, bool)> block = [&](int depth, int indent, bool inLoop) {
            const std::string pad(static_cast<std::size_t>(indent), ' ');
            std::string out;
            auto nested = [&](bool loop) { return block(depth - 1, indent + 1, loop); };
            const int count = 1 + below(3);
            for (int i = 0; i < count; ++i) {
                const std::string id = std::to_string(fresh++), v = "v" + id;
                switch (below(depth > 0 ? 14 : 6)) {
                    case 0: case 1: out += pad + "log.append(x + " + id + ")\n"; break;
                    case 2: out += pad + "if (x + " + id + ") % 3 == 0:\n" + pad + " return x * 100 + " + id + "\n"; break;
                    case 3: out += pad + "if (x + " + id + ") % 4 == 0:\n" + pad + " throw \"t" + id + "\"\n"; break;
                    case 4: out += pad + "if len(log) % 2 == 0:\n" + pad + (inLoop ? " break\n" : " x = x + 1\n"); break;
                    case 5: out += pad + (inLoop ? "if len(log) % 3 == 0:\n" + pad + " continue\n" : "log.append(x)\n"); break;
                    case 6: case 7: out += loopHead(pad, v) + pad + " x = x + " + v + "\n" + nested(true); break;
                    case 8: out += pad + "var " + v + " = 0\n" + pad + "while " + v + " < 3:\n" + pad + " " + v + " = " +
                                   v + " + 1\n" + nested(true); break;
                    case 9: out += pad + "try:\n" + nested(inLoop) + pad + "finally:\n" + nested(inLoop); break;
                    case 10: out += pad + "try:\n" + nested(inLoop) + pad + "catch " + (below(2) ? "String " : "") +
                                    "as " + v + ":\n" + pad + " log.append(" + v + ")\n" + nested(inLoop); break;
                    case 11: out += pad + "with Ctx(" + id + ") as " + v + ":\n" + pad + " log.append(" + v + ")\n" +
                                    nested(inLoop); break;
                    case 12: {   // an exit from an inner loop that a cleanup of the outer loop may override
                        const std::string inner = "v" + std::to_string(fresh++), exits[] = {"return x", "throw x", "break"};
                        out += loopHead(pad, v) + pad + " try:\n" + loopHead(pad + "  ", inner) +
                               pad + "   if (x + " + inner + ") % 2 == 0:\n" + pad + "    " + exits[below(3)] + "\n" +
                               pad + " finally:\n" + pad + "  if len(log) % 5 < 3:\n" + pad + "   " +
                               (below(2) ? "continue\n" : "break\n");
                    } break;
                    default: out += pad + "switch x % 3:\n" + pad + " case 0:\n" + block(depth - 1, indent + 2, inLoop) +
                                    pad + " default:\n" + block(depth - 1, indent + 2, inLoop); break;
                }
            }
            return out;
        };
        int mismatches = 0, completed = 0;
        for (unsigned iter = 0; iter < 1500; ++iter) {
            auto program = [&](bool asWhile) {
                rng.seed(0xF10 + iter);
                fresh = 0;
                loopsAsWhile = asWhile;
                return "var log = []\nclass Ctx:\n var _init_ = Function(self, n): self.n = n\n"
                       " var _enter_ = Function(self): return self.n\n"
                       " var _exit_ = Function(self): log.append(0 - self.n)\n"
                       "var go = Function():\n var f = InlineFunction(x):\n" + block(3, 2, false) +
                       " var out = []\n for i in range(4):\n  for j in [10, 20]:\n   try:\n"
                       "    out.append([i, f(i + j), j])\n   catch as err:\n    out.append(err)\n return out\n[go(), log]";
            };
            const std::string src = program(false);
            const std::string inlined = run1(true, src), called = run1(false, src);
            if ((inlined != called || called != run1(false, program(true))) && ++mismatches == 1)
                std::printf("first control-flow mismatch:\n%s\n", src.c_str());
            if (inlined.rfind("ERR:", 0) != 0) ++completed;
        }
        CHECK(mismatches == 0);
        CHECK(completed > 1400);   // a program that fails to compile compares nothing
        std::printf("control-flow fuzz: %d mismatches, %d completed\n", mismatches, completed);
    }

    // ---- binding fuzz: WHICH function does a name denote at a call? Three names are declared, hidden and bound
    //      again by every statement that can do it (var, =, for, catch, with, a parameter), in blocks that may
    //      not run, in class bodies, and from nested functions and methods; defaults inline lambdas next to
    //      captured parameters. The names are called with and without keywords, and serve as the callback of the
    //      builtins that take it into their own loop. `inspect` shows whether inlining left a trace in a class. ----
    {
        std::mt19937 rng(0xB19D);
        auto below = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
        const std::string pool[] = {"a", "b", "c"};
        auto name = [&] { return pool[below(3)]; };
        enum class Scope { Module, Function, Class };
        int fresh = 0;
        bool guaranteed = false;   // some programs: any InlineFunction may turn out not to be inlinable
        NameSet declared;   // at module level: a name that is bound nowhere would not compile
        auto literal = [&] {
            const std::string k = std::to_string(below(9));
            const std::string signatures[] = {"(x)", "(x)", "(x: Integer) -> Integer", "(x: [Integer, String], y = x)",
                                              "(x, y: Integer = len([x, x])) -> [Integer, None]", "(y = 1, x = " + k + ")"};
            const std::string head = (guaranteed && below(2) ? "InlineFunction" : "Function") + signatures[below(6)] + ": return ";
            switch (below(4)) {
                case 0: return head + "x * 2 + " + k;
                case 1: return head + "0 - x - " + k;
                case 2: return head + "(" + name() + "(x - 1) if x > 0 else " + k + ")";
                default: return head + "[x, " + k + "]";
            }
        };
        auto defaultValue = [&](const std::string& earlier) {
            const std::string k = std::to_string(below(9)), key = "key = Function(y): return 0 - y";
            switch (below(5)) {
                case 0: return k;
                case 1: return "(Function(y): return y + " + k + ")(" + earlier + ")";
                case 2: return std::string(below(2) ? "max" : "min") + "([" + earlier + ", " + k + ", 4], " + key + ")";
                case 3: return "sorted([" + earlier + ", " + k + ", 4], " + key + ")[0]";
                default: return "(InlineFunction(y, z = " + k + "): return y * z)(" + earlier + ")";
            }
        };
        // mayRebind: not inside a function, whose nested functions may not bind its names again.
        std::function<std::string(int, int, Scope, bool)> block = [&](int depth, int indent, Scope scope, bool mayRebind) {
            const std::string pad(static_cast<std::size_t>(indent), ' ');
            std::string out;
            auto bind = [&](const std::string& n) { if (scope == Scope::Module) declared.insert(n); return n; };
            auto nested = [&](int deeper = 1) { return block(depth - 1, indent + deeper, scope, mayRebind); };
            auto guarded = [&](const std::string& statement) {   // the name may be unset, or no function
                const std::string error = "e" + std::to_string(fresh++);
                return pad + "try:\n" + pad + " " + statement + "\n" +
                       pad + "catch as " + error + ":\n" + pad + " log.append(String(" + error + "))\n";
            };
            auto call = [&] {
                const std::string target = name();
                const std::string arg = std::to_string(below(4)), three = "[3, 1, " + arg + "]";
                const std::string calls[] = {target + "(" + arg + ")", target + "(x = " + arg + ")", target + "(y = 5, x = " + arg + ")",
                                             "max(" + three + ", key = " + target + ")", "sorted(" + three + ", key = " + target + ")"};
                const int kind = below(8);
                return guarded(kind < 5 ? "log.append(" + calls[kind] + ")"
                                        : std::string("for m in ") + (kind < 7 ? "map" : "filter") + "(" + target + ", " + three +
                                          "):\n" + pad + "  log.append(m)");
            };
            const int count = 2 + below(3);
            for (int i = 0; i < count; ++i) {
                const std::string id = std::to_string(fresh++);
                switch (below(depth > 0 ? 17 : 6)) {
                    case 0: case 1: case 2: out += call(); break;
                    case 3: case 4: out += pad + "var " + bind(name()) + " = " + literal() + "\n"; break;
                    case 5: if (mayRebind) out += guarded(name() + " = Function(x): return \"again " + id + "\""); break;
                    case 6: case 7: out += pad + "if len(log) % 2 == 0:\n" + nested() + (below(2) ? pad + "else:\n" + nested() : ""); break;
                    case 8: out += pad + "for " + bind(below(3) ? "i" + id : name()) + " in range(" + std::to_string(below(3)) + "):\n" + nested(); break;
                    case 9: out += pad + "try:\n" + pad + " if len(log) % 3 == 0:\n" + pad + "  throw \"t" + id + "\"\n" + nested() +
                                   pad + "catch as " + bind(below(3) ? "i" + id : name()) + ":\n" + nested(); break;
                    case 10: out += pad + "try:\n" + pad + " try:\n" + pad + "  if len(log) % 3 == 0:\n" + pad + "   throw \"t" + id + "\"\n" +
                                    nested(2) + pad + " finally:\n" + nested(2) + pad + "catch as i" + id + ":\n" + pad + " log.append(String(i" + id + "))\n"; break;
                    case 11: out += pad + "with Ctx() as " + bind(below(3) ? "i" + id : name()) + ":\n" + nested(); break;
                    case 12: out += pad + "switch len(log) % 3:\n" + pad + " case 0:\n" + nested(2) + pad + " case 1:\n" + nested(2); break;
                    case 13: case 14: {   // a function with parameters of these names, called with helpers
                        const std::string p = name(), q = p == "a" ? "b" : "a";
                        out += pad + "var f" + id + " = Function(" + p + ", " + q + " = 3):\n" +
                               block(depth - 1, indent + 1, Scope::Function, false) + pad + " return 0\n" +
                               pad + "discard f" + id + "(Function(x): return \"argument\")\n";
                        if (mayRebind) {  // a function that binds an outer name again, or only a name of its own
                            const std::string n = name();
                            out += pad + "var g" + id + " = Function(" + (below(3) ? "" : n + " = 1") + "):\n" + pad + " " + n +
                                   " = Function(x): return \"patched " + id + "\"\n" + guarded("if len(log) % 2 == 0:\n" + pad + "  g" + id + "()");
                            if (scope == Scope::Module) out += call();
                            else if (below(2)) out += pad + "var " + bind(n) + " = " + literal() + "\n";
                        }
                    } break;
                    case 15: if (scope == Scope::Class) break;
                        out += pad + "class K" + id + ":\n" + block(depth - 1, indent + 1, Scope::Class, mayRebind) + pad + " var first = " +
                               defaultValue("1") + "\n" + pad + "log.append(inspect(K" + id + "))\n"; break;
                    default: out += pad + "var h" + id + " = Function(a, b = " + defaultValue("a") + ", c = " + defaultValue("b") + ", d = 7):\n" +
                                    pad + " return Function(): return [a, b, c, d]\n" + pad + "log.append(h" + id + "(2)())\n"; break;
                }
            }
            return out.empty() ? pad + "pass\n" : out;
        };
        int mismatches = 0, completed = 0;
        for (int iter = 0; iter < 2000; ++iter) {
            declared.clear();
            guaranteed = below(4) == 0;
            std::string src = "var log = []\nclass Ctx:\n var _enter_ = Function(self): return 5\n var _exit_ = Function(self): pass\n" +
                              block(3, 0, Scope::Module, true);
            for (const auto& n : pool) if (!declared.count(n)) src += "var " + n + " = 0\n";
            src += "log";
            const std::string inlined = run1(true, src), called = run1(false, src);
            if (inlined.find("InlineFunction") != std::string::npos) continue;   // the guarantee: an error, never a call
            if (called.rfind("ERR:", 0) != 0) ++completed;
            if (inlined != called && ++mismatches == 1)
                std::printf("first binding mismatch:\n%s\n%s\n%s\n", src.c_str(), inlined.c_str(), called.c_str());
        }
        CHECK(mismatches == 0);
        CHECK(completed > 1000);
        std::printf("binding fuzz: %d mismatches, %d completed\n", mismatches, completed);
    }

    // (Firing — that a candidate call actually becomes inline codegen, not a normal call — is confirmed
    // out-of-band: the CLI traceback of an inlined body shows no separate lambda frame, whereas
    // `--no-inline` restores it; and the bench workload shows the speedup. Here we assert correctness
    // and on==off equivalence, which is the load-bearing guarantee.)

    // ---- adversarial edge battery (each empirically hunted for on!=off divergence) ----
    const char* edges[] = {
        // top-level (module-scope) capture: the body reads a module var; rebind must resolve it in place
        "var base = 10\n(Function(x): return x + base)(5)",
        // a nested function that CALLS a const-fn from an OUTER scope must NOT inline it (const tracking is
        // per-proto) and must still compute correctly via a normal call
        "var f = Function():\n var base = 100\n var g = Function(x): return x + base\n"
        " var h = Function():\n  return g(5)\n return h()\nf()",
        // an inner `var` shadows an outer const-fn name -> inner is the callee, outer is untouched
        "var sq = Function(x): return x * x\n"
        "var f = Function():\n var sq = Function(x): return x + 1000\n return sq(5)\nf()",
        // a const-fn used BOTH inlined (by name) AND passed first-class (the shared AST must not be mutated)
        "var sq = Function(x): return x * x\n[sq(6), List(map(sq, range(4)))]",
        // deep const-fn chain (each calls the previous) — inlines nest, value stays correct
        "var a = Function(x): return x + 1\nvar b = Function(x): return a(x) + 1\n"
        "var c = Function(x): return b(x) + 1\nvar d = Function(x): return c(x) + 1\nd(10)",
        // fused for + return out of the enclosing function from inside the fused body
        "var f = Function(xs):\n for x in map(Function(v): return v * 10, xs):\n  if x == 20:\n   return x\n"
        " return -1\nf([1, 2, 3])",
        // fused filter with a side-effecting predicate: evaluated exactly once per element, in order
        "var log = []\nvar out = []\nfor x in filter(Function(v):\n log.append(v)\n return v % 2 == 0\n, range(5)):\n"
        " out.append(x)\n[out, log]",
        // fused loop body MUTATES the captured var between elements — capture must be read in place
        "var base = 0\nvar out = []\nfor x in map(Function(e): return e + base, range(5)):\n"
        " base = base + 1\n out.append(x)\nout",
        // eager consumers over map/filter (NOT fused — the lazy builtin path; must be identical on/off)
        "List(map(Function(x): return x * x, range(6)))",
        "List(filter(Function(x): return x % 2 == 0, range(10)))",
        "List(Set(map(Function(x): return x % 3, range(9))))",
        "sum(map(Function(x): return x * x, range(5)))",
        "len(List(filter(Function(x): return x > 3, range(20))))",
        // eager consumer over a NON-literal callback (a const-fn name) — normal lazy path
        "var f = Function(x): return x + 1\nList(map(f, range(4)))",
        // a captured CONTAINER may be mutated from a nested function (only rebinding the NAME is banned)
        "var f = Function():\n var acc = []\n var g = Function(x): discard acc.append(x)\n g(1)\n g(2)\n"
        " return acc\nf()",
        // nested inline literal inside a fused map body
        "var out = []\nfor x in map(Function(e): return (Function(z): return z + 1)(e), range(5)):\n"
        " out.append(x)\nout",
        // fused map over a string source (iterates characters)
        "var out = []\nfor c in map(Function(ch): return ch + \"!\", \"abc\"):\n out.append(c)\nout",
    };
    for (const char* s : edges) CHECK(same(s));

    // pin a few adversarial values (inlining ON)
    CHECK(on("var base = 10\n(Function(x): return x + base)(5)") == "15");
    CHECK(on("var f = Function():\n var base = 100\n var g = Function(x): return x + base\n"
             " var h = Function():\n  return g(5)\n return h()\nf()") == "105");
    CHECK(on("var sq = Function(x): return x * x\n"
             "var f = Function():\n var sq = Function(x): return x + 1000\n return sq(5)\nf()") == "1005");
    CHECK(on("var base = 0\nvar out = []\nfor x in map(Function(e): return e + base, range(5)):\n"
             " base = base + 1\n out.append(x)\nout") == "[0, 2, 4, 6, 8]");
    CHECK(on("var f = Function():\n var acc = []\n var g = Function(x): discard acc.append(x)\n g(1)\n"
             " g(2)\n return acc\nf()") == "[1, 2]");

    // ---- write-through-closure ban: fires identically WITH and WITHOUT inlining (validation-always-on),
    //      and rejects the SAME program in both modes with the SAME structured message ----
    {
        const char* rebindCapture =
            "var f = Function():\n var c = 0\n var g = Function():\n  c = c + 1\n  return c\n return g()\nf()";
        std::string onR = run1(true, rebindCapture), offR = run1(false, rebindCapture);
        CHECK(onR == offR);                                          // rejected identically in both modes
        CHECK(onR.rfind("ERR:", 0) == 0);                            // it is an error (compile-time)
        CHECK(onR.find("captured from an enclosing function") != std::string::npos);  // the exact reason
        // a tuple-unpack target that rebinds a captured var is banned too
        const char* tupleCapture =
            "var f = Function():\n var a = 1\n var g = Function():\n  a, b = 2, 3\n  return a\n return g()\nf()";
        CHECK(run1(true, tupleCapture) == run1(false, tupleCapture));
        CHECK(run1(true, tupleCapture).find("captured from an enclosing function") != std::string::npos);
        // LEGITIMATE writes must NOT be rejected (module global, own local, captured-container element):
        CHECK(run1(true, "var n = 0\nvar f = Function(): return n\nn = 5\nf()") == "5");   // module global write
        CHECK(run1(true, "var f = Function():\n var box = [0]\n var g = Function():\n  box[0] = box[0] + 1\n"
                         "  return box[0]\n return g() + g()\nf()") == "3");                 // captured container
    }

    // (GC soak — inlined bodies / fused loops / hidden $inl/$cmb slots keeping every intermediate handle
    // rooted — is exercised at the user-code layer by the `--gc-threshold 1` .ki soak tests
    // script_spec_cheapcall_soak / script_spec_inline_adversarial_soak (and their _noinl differentials),
    // which run under ASan. The differential harness here owns the on==off invariant over the FUZZED
    // space, which a fixed .ki golden cannot express.)

    // ---- flag-latch guard (embedding API): a fresh VM with the flag set BEFORE running is the supported
    //      usage and both modes yield identical values; this locks that setInliningEnabled is honored and
    //      that inlining is result-preserving even under the debug switch. ----
    {
        KiritoVM v1; v1.installStandardLibrary(); v1.setInliningEnabled(true);
        KiritoVM v2; v2.installStandardLibrary(); v2.setInliningEnabled(false);
        const char* prog = "var sq = Function(x): return x * x\nvar t = 0\nfor i in range(10):\n t = t + sq(i)\nt";
        CHECK(v1.stringify(v1.runSource(prog)) == v2.stringify(v2.runSource(prog)));
        CHECK(v1.inliningEnabled() == true && v2.inliningEnabled() == false);
    }

    return RUN_TESTS();
}
