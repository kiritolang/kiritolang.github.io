// Function inlining changes speed, not results: three seeded generators build thousands of programs (shapes of
// inlinable calls, colliding names, crossing control flow, rebinding) and each one must give the same value or the
// same error with inlining on and off. C++ because this is the differential CLAUDE.md names: the same generated
// source under two VM configurations in one process. Kirito has no eval, so a .ki version would need several
// thousand child processes. The fixed battery, the pinned values and the closure-write ban are
// tests/scripts/inlining_changes_speed_not_results.ki (every golden also runs with --no-inline).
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
    vm.setInliningEnabled(inlining);
    try { return vm.stringify(vm.runSource(src)); }
    catch (const KiritoError& e) { return std::string("ERR:") + e.what(); }
    catch (const std::exception& e) { return std::string("STD:") + e.what(); }
}

// The same source run by evalIn in a scope that is not a module (its top-level names are read by name), under a
// parent scope that binds `base` and `fromparent` (read by name from the chain): the inliner splices bodies that read
// such names, so these must agree on and off too. A body the module run also refuses to inline (the guarantee
// error, which --no-inline turns into a call) is skipped as the module comparison skips it.
static std::string runEval(bool inlining, const std::string& src) {
    KiritoVM vm;
    vm.setInliningEnabled(inlining);
    RootScope rs(vm);
    Handle parent = rs.add(vm.newScope(vm.global()));
    static_cast<EnvValue&>(vm.arena().deref(parent)).define(vm.arena(), "base", vm.makeInt(3));
    static_cast<EnvValue&>(vm.arena().deref(parent)).define(vm.arena(), "fromparent", vm.makeInt(41));
    Handle scope = rs.add(vm.newScope(parent));
    try { return vm.stringify(vm.evalIn(src, scope)); }
    catch (const KiritoError& e) { return std::string("ERR:") + e.what(); }
    catch (const std::exception& e) { return std::string("STD:") + e.what(); }
}
static int evalMismatches = 0, evalCompared = 0;
static void evalAgrees(const std::string& src, const std::string& moduleInlined) {
    const std::string on = runEval(true, src), off = runEval(false, src);
    if (on.find("InlineFunction") != std::string::npos && moduleInlined.find("InlineFunction") != std::string::npos)
        return;   // a guarantee error the module run gives as well: --no-inline makes it a call in both
    ++evalCompared;
    if (on != off && ++evalMismatches <= 3)
        std::printf("eval-scope mismatch:\n%s\n-- on: %s\n-- off: %s\n", src.c_str(), on.c_str(), off.c_str());
}

int main() {
    // ---- property/fuzz: randomly assemble small programs mixing inlinable literals, const-bound-local
    //      helpers, map/filter fusion, captures, shadowing, and non-inlinable shapes; assert inline
    //      ON == OFF for every one. Seeded for reproducibility. This is the deep guard on "speed, not
    //      results" — it exercises far more shapes (and their interactions) than the fixed battery. ----
    {
        std::mt19937 rng(0xC0FFEE);
        auto pick = [&](std::initializer_list<const char*> xs) {
            auto it = xs.begin(); std::advance(it, rng() % xs.size()); return std::string(*it);
        };
        int mismatches = 0, completed = 0;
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
            const std::string inlined = run1(true, src);
            if (inlined != run1(false, src) && ++mismatches == 1) std::printf("first shape mismatch:\n%s\n", src.c_str());
            if (inlined.rfind("ERR:", 0) != 0 && inlined.rfind("STD:", 0) != 0) ++completed;
            evalAgrees(src, inlined);
            evalAgrees(src.substr(src.find('\n') + 1), inlined);   // without its `var base`: the parent's, by name
        }
        CHECK(mismatches == 0);
        CHECK(completed == 400);   // every generated shape is a valid program; one that throws compares nothing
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
            evalAgrees(src, inlined);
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
            evalAgrees(src, inlined);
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
            evalAgrees(src, inlined);
            if (inlined.find("InlineFunction") != std::string::npos) continue;   // the guarantee: an error, never a call
            if (called.rfind("ERR:", 0) != 0) ++completed;
            if (inlined != called && ++mismatches == 1)
                std::printf("first binding mismatch:\n%s\n%s\n%s\n", src.c_str(), inlined.c_str(), called.c_str());
        }
        CHECK(mismatches == 0);
        CHECK(completed > 1000);
        std::printf("binding fuzz: %d mismatches, %d completed\n", mismatches, completed);
    }

    CHECK(evalMismatches == 0);
    CHECK(evalCompared > 3000);
    std::printf("eval-scope differential: %d mismatches of %d compared\n", evalMismatches, evalCompared);

    // (GC soak — inlined bodies / fused loops / hidden $inl/$cmb slots keeping every intermediate handle
    // rooted — is exercised at the user-code layer by the `--gc-threshold 1` .ki soak tests
    // script_spec_cheapcall_soak / script_spec_inline_adversarial_soak (and their _noinl differentials),
    // which run under ASan. The differential harness here owns the on==off invariant over the FUZZED
    // space, which a fixed .ki golden cannot express.)

    // ---- flag-latch guard (embedding API): a fresh VM with the flag set BEFORE running is the supported
    //      usage and both modes yield identical values; this locks that setInliningEnabled is honored and
    //      that inlining is result-preserving even under the debug switch. ----
    {
        KiritoVM v1; v1.setInliningEnabled(true);
        KiritoVM v2; v2.setInliningEnabled(false);
        const char* prog = "var sq = Function(x): return x * x\nvar t = 0\nfor i in range(10):\n t = t + sq(i)\nt";
        CHECK(v1.stringify(v1.runSource(prog)) == v2.stringify(v2.runSource(prog)));
        CHECK(v1.inliningEnabled() == true && v2.inliningEnabled() == false);
    }

    return RUN_TESTS();
}
