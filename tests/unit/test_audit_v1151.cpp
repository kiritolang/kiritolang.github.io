// Audit regressions that only the C++ embedding API can reach. Everything a Kirito program can drive moved to
// tests/scripts/audit_v1151_regressions.ki and tests/scripts/deep_audit_fixes_regressions.ki. What stays here
// cannot be a .ki test: it needs a second KiritoVM on the same thread, a frozen module registered with
// registerSourceModule, or the KiritoError::file field as C++ sees it.
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// Run a program; true iff it completes without throwing (asserts inside throw on failure). A failure prints the error,
// so a failing assert names itself.
static bool ok(KiritoVM& vm, const std::string& src) {
    try {
        vm.runSource(src);
        return true;
    } catch (const std::exception& e) {
        std::printf("  error: %s\n", e.what());
        return false;
    }
}

int main() {
    // ===== A19.1-1: a user-class instance's _hash_/_eq_/_bool_ dispatch through its OWNING VM, so a
    // SECOND VM constructed on the same thread doesn't misroute them (multi-VM isolation contract). =====
    {
        KiritoVM a;
        KiritoVM b;      // constructed AFTER a -> activeVM() == &b for the rest of the scope
        (void)b;
        // Define the class AND exercise its dunders in ONE run on `a` (runSource doesn't persist across
        // calls). The K instances are owned by `a`; their _hash_/_eq_/_bool_ must dispatch through `a`
        // even though `b` is the thread's active VM — otherwise a's class handle is deref'd in b's arena.
        CHECK(ok(a, R"(
class K:
    var _init_ = Function(self, v):
        self.v = v
    var _hash_ = Function(self):
        return self.v
    var _eq_ = Function(self, o):
        return self.v == o.v
    var _bool_ = Function(self):
        return self.v != 0
assert len({K(1), K(2), K(1)}) == 2          # _hash_ + _eq_ via A
assert (K(1) in {K(1), K(2)})                # _eq_/_hash_ via A
assert Bool(K(0)) == False and Bool(K(5)) == True    # _bool_ via A
)"));
    }

    // ===== A02-2: a frozen module hides a `_private` top-level name but still exports a `_dunder_`
    // (trailing underscore = not private) and ordinary names. =====
    {
        KiritoVM vm;
        vm.registerSourceModule("priv_export_mod", R"KI(
var _secret = 42
var _dunder_ = 7
var trailing_ = 1
var value = 99
)KI");
        CHECK(ok(vm, R"(
var m = import("priv_export_mod")
assert m.value == 99 and m.trailing_ == 1
assert not hasattr(m, "_secret")     # single-leading-underscore private is hidden
assert m._dunder_ == 7               # trailing-underscore name is NOT private -> exported
)"));
    }

    // ===== A02-1: compiler-generated hidden temporaries ($with0/$exc0) must NOT leak into a frozen module's
    // public exports (a top-level `with` would otherwise pin its context manager for the module's life). =====
    {
        KiritoVM vm;
        vm.registerSourceModule("hidden_export_mod", R"KI(
class Ctx:
    var _enter_ = Function(self):
        return self
    var _exit_ = Function(self):
        return False
with Ctx() as x:
    var inside = 1
var value = 42
)KI");
        CHECK(ok(vm, R"(
var m = import("hidden_export_mod")
assert not ("$" in inspect(m))       # no compiler-hidden temporary in the exports
assert m.value == 42                  # ordinary top-level names still export
)"));
    }

    // ===== An error escaping a frozen module's function names the DEFINING chunk in KiritoError::file. =====
    {
        KiritoVM vm;
        vm.registerSourceModule("auditmod", "var f = Function():\n    return 1 + \"x\"\n");
        bool threw = false;
        try {
            vm.runSource("var m = import(\"auditmod\")\nm.f()\n");
        } catch (const KiritoError& e) {
            threw = true;
            CHECK(e.file == "<auditmod>");
        }
        CHECK(threw);
    }

    return RUN_TESTS();
}
