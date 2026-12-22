// test_exceptions_deep.cpp — the C++/Kirito exception boundary from every angle.
//
// Coverage (each block below is one CHECK-cluster):
//   A) The exception HIERARCHY itself — KiritoError IS-A KiritoThrow IS-A std::exception.
//   B) C++ catching KiritoError via each of the three legal catch types.
//   C) C++ catching KiritoThrow via KiritoThrow& (payload access) AND std::exception&.
//   D) A native function that throws std::runtime_error escapes as std::exception; runSource
//      degrades an uncaught throw into KiritoError so a whole-script embedder needs only one arm.
//   E) The Kirito value inside a caught KiritoThrow is a LIVE handle — stringify + kind checks
//      still work at the catch site.
//   F) A KiritoThrow carrying an INSTANCE preserves the type (not just the string form) so an
//      embedder that wants to route on class identity can do so via cls.equals.
//   G) Deeply nested C++ calls (native -> Kirito -> native -> Kirito -> throw) unwind cleanly.
//   H) Fuzz: throw ~1000 different value shapes; every one round-trips through the boundary
//      without corruption + is stringify-safe.
//   J) The VM is REUSABLE after every exception path (no leaked GC state, no broken invariant).
//   K) The catch-order pitfall — `catch (KiritoThrow&)` first WOULD miss KiritoError's message;
//      we prove the correct order works.
// C++ because every case catches on the C++ side or calls through the C++ API. What `ki` reports for an uncaught
// throw (a cyclic List, a _str_ that throws) is tests/scripts/uncaught_throw_reports_the_value.ki.

#include <array>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <string>
#include <typeinfo>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

static std::string evalStr(KiritoVM& vm, const std::string& src) {
    return vm.stringify(vm.runSource(src));
}

int main() {
    // ============================================================================================
    // A) Hierarchy: RTTI + dynamic_cast confirm the derivation is what we said it is.
    // ============================================================================================
    {
        KiritoError e("msg", SourceSpan{});
        KiritoThrow* asThrow = &e;                              // implicit up-cast
        std::exception* asStd = &e;                             // ditto through the base
        CHECK(asThrow != nullptr);
        CHECK(asStd != nullptr);
        CHECK(std::string(asStd->what()) == "msg");             // KiritoError overrides what()

        // A plain KiritoThrow has a generic what() (no VM at construction time to stringify).
        KiritoThrow t(Handle{}, SourceSpan{});
        CHECK(std::string(t.what()) == "Kirito value thrown");
        std::exception* asStd2 = &t;
        CHECK(std::string(asStd2->what()) == "Kirito value thrown");
    }

    // ============================================================================================
    // B) C++ catches a KiritoError — the three legal catch shapes must all succeed.
    // ============================================================================================
    {
        KiritoVM vm;
        auto expect = [&](const char* label, auto&& catchIt) {
            bool caught = false;
            try { vm.runSource("throw \"boom\"\n"); } catch (...) { caught = catchIt(std::current_exception()); }
            CHECK(caught);
            (void)label;
        };
        // via KiritoError&
        expect("KiritoError", [](std::exception_ptr p) {
            try { std::rethrow_exception(p); } catch (const KiritoError& e) { return std::string(e.what()).find("boom") != std::string::npos; }
            catch (...) { return false; }
        });
        // via KiritoThrow&
        expect("KiritoThrow", [](std::exception_ptr p) {
            try { std::rethrow_exception(p); } catch (const KiritoThrow& t) {
                // KiritoError uses the message-what(); the KiritoError type IS-A KiritoThrow so
                // dynamic_cast confirms the identity if the embedder wants it.
                return dynamic_cast<const KiritoError*>(&t) != nullptr;
            } catch (...) { return false; }
        });
        // via std::exception&
        expect("std::exception", [](std::exception_ptr p) {
            try { std::rethrow_exception(p); } catch (const std::exception& e) { return std::string(e.what()).find("boom") != std::string::npos; }
            catch (...) { return false; }
        });
    }

    // ============================================================================================
    // C) C++ catches a KiritoThrow from a DIRECT callable invocation — both via KiritoThrow&
    //    (payload) and via std::exception& (uniform embedder catch).
    // ============================================================================================
    {
        KiritoVM vm;
        Handle fn = vm.runSource("Function(): throw \"hi\"\n");
        // KiritoThrow arm — payload is a live handle
        try {
            std::array<Handle, 0> a{};
            vm.arena().deref(fn).call(vm, a);
            CHECK(false && "expected throw");
        } catch (const KiritoThrow& t) {
            CHECK(vm.stringify(t.value) == "hi");
            // A KiritoThrow is NOT a KiritoError.
            CHECK(dynamic_cast<const KiritoError*>(&t) == nullptr);
        }
        // std::exception arm — .what() is the generic label
        try {
            std::array<Handle, 0> a{};
            vm.arena().deref(fn).call(vm, a);
            CHECK(false && "expected throw");
        } catch (const std::exception& e) {
            CHECK(std::string(e.what()) == "Kirito value thrown");
        }
    }

    // ============================================================================================
    // D) A native that throws std::runtime_error — Kirito's boundary catches it and, if uncaught
    //    at the Kirito level, runSource wraps it into a KiritoError.
    // ============================================================================================
    {
        KiritoVM vm;
        vm.registerGlobal("blowup", vm.arena().alloc(std::make_unique<NativeFunction>(
            "blowup", [](KiritoVM&, std::span<const Handle>) -> Handle {
                throw std::runtime_error("native error");
            })));
        // At the Kirito top level: an uncaught native throw becomes a KiritoError with the message.
        try {
            vm.runSource("blowup()\n");
            CHECK(false && "expected throw");
        } catch (const std::exception& e) {
            CHECK(std::string(e.what()).find("native error") != std::string::npos);
        }
        // ...and Kirito can catch the same native throw as a String value via bare catch.
        CHECK(evalStr(vm, "try:\n    blowup()\n    \"unreached\"\ncatch String as s:\n    s\n").find("native error") != std::string::npos);
    }

    // ============================================================================================
    // E) The Kirito value inside a caught KiritoThrow is a LIVE handle — every value kind survives.
    // ============================================================================================
    {
        KiritoVM vm;
        struct Case { const char* src; const char* wantKind; const char* wantStr; };
        Case cases[] = {
            {"throw 42\n",                 "Integer", "42"},
            {"throw 3.5\n",                "Float",   "3.5"},
            {"throw True\n",               "Bool",    "True"},
            {"throw None\n",               "None",    "None"},
            {"throw \"hello\"\n",          "String",  "hello"},
            {"throw [1, 2, 3]\n",          "List",    "[1, 2, 3]"},
            {"throw {\"k\": 1}\n",         "Dict",    "{'k': 1}"},
            {"throw {1, 2}\n",             "Set",     ""},         // Set order is unspecified: kind and size only
            {"throw Bytes([1,2,3])\n",     "Bytes",   "b'\\x01\\x02\\x03'"},
        };
        for (const auto& c : cases) {
            Handle fn = vm.runSource(std::string("Function(): ") + c.src);
            try {
                std::array<Handle, 0> a{};
                vm.arena().deref(fn).call(vm, a);
                CHECK(false && "expected throw");
            } catch (const KiritoThrow& t) {
                Value v(vm, t.value);
                CHECK(v.typeName() == c.wantKind);
                if (c.wantStr[0]) CHECK(vm.stringify(t.value) == c.wantStr);
                else CHECK(v.len() == 2);
            }
        }
    }

    // ============================================================================================
    // F) An INSTANCE thrown preserves the class identity (an embedder can route on it).
    //    Each runSource lives in a fresh module scope, so the class definition + factory that
    //    returns the throwing closure must be in the SAME source.
    // ============================================================================================
    {
        KiritoVM vm;
        Handle fn = vm.runSource(R"KI(
class MyErr:
    var _init_ = Function(self, code, msg):
        self.code = code
        self.msg = msg
    var _str_ = Function(self) -> String:
        return "MyErr(" + String(self.code) + ", " + self.msg + ")"
Function(): throw MyErr(42, "nope")
)KI");
        try {
            std::array<Handle, 0> a{};
            vm.arena().deref(fn).call(vm, a);
            CHECK(false && "expected throw");
        } catch (const KiritoThrow& t) {
            Value v(vm, t.value);
            CHECK(v.typeName() == "MyErr");
            CHECK(vm.stringify(t.value) == "MyErr(42, nope)");
            // Attributes are still reachable.
            const auto& inst = static_cast<const InstanceValue&>(vm.arena().deref(t.value));
            auto it = inst.attrs.find("code");
            CHECK(it != inst.attrs.end());
            CHECK(Value(vm, it->second).asInt("code") == 42);
        }
    }

    // ============================================================================================
    // G) Deeply nested C++ -> Kirito -> C++ -> Kirito -> throw. The throw must unwind cleanly
    //    across the full C++ frame chain and still be catchable at the top.
    // ============================================================================================
    {
        KiritoVM vm;
        vm.registerGlobal("apply", vm.arena().alloc(std::make_unique<NativeFunction>(
            "apply", [](KiritoVM& kv, std::span<const Handle> a) -> Handle {
                std::array<Handle, 1> args{a[1]};
                return kv.arena().deref(a[0]).call(kv, args);   // recurse into Kirito
            })));
        CHECK(evalStr(vm, R"KI(
var deep = Function(n):
    if n == 0:
        throw "hit bottom"
    return apply(deep, n - 1)
try:
    apply(deep, 12)
catch String as e:
    e
)KI") == "hit bottom");
    }

    // ============================================================================================
    // H) Fuzz: throw random-ish shapes; each one round-trips through the C++ boundary.
    // ============================================================================================
    {
        KiritoVM vm;
        std::mt19937 rng(0xA55A);
        for (int i = 0; i < 200; ++i) {
            std::uniform_int_distribution<int> kind(0, 5);
            // expr is the thrown literal; want is how stringify must show it (a top-level String bare, the others as
            // the literal). A Float is compared by value: its shortest digits need not match the literal's.
            std::string expr, want;
            const int shape = kind(rng);
            switch (shape) {
                case 0: expr = want = std::to_string(rng()); break;                                       // Integer
                case 1: expr = std::to_string(static_cast<double>(rng()) / 1e9); break;                   // Float
                case 2: want = "str-" + std::to_string(rng() & 0xFFFF); expr = "\"" + want + "\""; break;  // String
                case 3: expr = want = "[" + std::to_string(rng() & 0xFFF) + ", " + std::to_string(rng() & 0xFFF) + "]"; break;
                case 4: want = "{'k': " + std::to_string(rng() & 0xFF) + "}"; expr = "{\"k\": " + want.substr(6); break;
                case 5: expr = want = "True"; break;
            }
            Handle fn = vm.runSource("Function(): throw " + expr + "\n");
            try {
                std::array<Handle, 0> a{};
                vm.arena().deref(fn).call(vm, a);
                CHECK(false && "expected throw");
            } catch (const KiritoThrow& t) {
                std::string s = vm.stringify(t.value);
                if (shape == 1) CHECK(Value(vm, t.value).isFloat() && std::stod(s) == std::stod(expr));
                else CHECK(s == want);
            }
        }
    }

    // ============================================================================================
    // J) VM reusability: after each exception path above, the VM is still functional.
    // ============================================================================================
    {
        KiritoVM vm;
        for (int i = 0; i < 20; ++i) {
            try { vm.runSource("throw " + std::to_string(i) + "\n"); }
            catch (const std::exception&) { /* swallow */ }
            CHECK(evalStr(vm, "1 + " + std::to_string(i)) == std::to_string(1 + i));
        }
    }

    // ============================================================================================
    // K) Catch-order pitfall demonstration — this is the RIGHT order (KiritoError first).
    // ============================================================================================
    {
        KiritoVM vm;
        auto runIt = [&](const char* src) {
            std::string kind = "?";
            try {
                vm.runSource(src);
            } catch (const KiritoError& e) {  // subclass first
                kind = "KiritoError:" + std::string(e.what());
            } catch (const KiritoThrow&) {
                kind = "KiritoThrow";
            } catch (const std::exception&) {
                kind = "std::exception";
            }
            return kind;
        };
        // A parser error is a KiritoError.
        CHECK(runIt("this is not code\n").find("KiritoError") == 0);
        // A Kirito `throw` at the top level is also translated to KiritoError by runSource.
        CHECK(runIt("throw \"x\"\n").find("KiritoError") == 0);
        // (There is NO way to receive a bare KiritoThrow from runSource — the wrap is universal.)
    }

    return RUN_TESTS();
}
