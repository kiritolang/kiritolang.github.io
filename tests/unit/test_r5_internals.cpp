// Round-2 internals pinned from C++, because the C++ side is the contract and Kirito cannot see it: GC live counts
// and reclamation of rooted/unrooted/cyclic values (setGcEnabled, collectGarbage, liveCount, RootScope), the
// Analyzer class's warnings as objects, and the serial/dumpfmt codec
// functions on a hand-built graph. The language cases this file used to hold are goldens:
// recursion_guard_constants_and_locals_read_early.ki, names_are_resolved_before_the_program_runs.ki,
// tensor_einsum_labels_backward_depth_and_gradient_warnings.ki and json_number_forms.ki.
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// Analyzer warning messages (no file:line:col prefix), straight from the AST.
static std::vector<std::string> warn(const std::string& src) {
    Parser parser(Lexer(src).tokenize());
    ast::Program program = parser.parseProgram();
    Analyzer analyzer;
    std::vector<std::string> msgs;
    for (const auto& w : analyzer.analyze(program)) msgs.push_back(w.message);
    return msgs;
}
static bool hasWarn(const std::vector<std::string>& v, const std::string& needle) {
    for (const auto& s : v) if (s.find(needle) != std::string::npos) return true;
    return false;
}

int main() {
    // ============================================================================================
    // 1) GC stress from C++: rooted survival, manual collection, and CYCLE reclamation.
    // ============================================================================================
    {
        KiritoVM vm;
        vm.setGcEnabled(false);  // drive collection by hand so counts are deterministic

        // A globally-rooted list survives; a peer that nothing roots is reclaimed.
        Handle kept = vm.alloc(std::make_unique<ListVal>());
        static_cast<ListVal&>(vm.arena().deref(kept)).elems = {vm.makeInt(1), vm.makeInt(2), vm.makeInt(3)};
        vm.registerGlobal("kept", kept);   // reachable from the module scope

        Handle dropped = vm.alloc(std::make_unique<ListVal>());
        static_cast<ListVal&>(vm.arena().deref(dropped)).elems = {vm.makeInt(9)};
        (void)dropped;                      // no root holds it

        std::size_t before = vm.liveCount();
        vm.collectGarbage();
        CHECK(vm.liveCount() < before);                        // at least the unrooted list was reclaimed
        CHECK(vm.arena().deref(kept).kind() == ValueKind::List);  // survivor still valid
        CHECK(static_cast<ListVal&>(vm.arena().deref(kept)).elems.size() == 3);
        CHECK_THROWS_MSG(vm.arena().deref(dropped), "dangling handle");               // its slot was swept (now dangles)

        // A RootScope keeps an intermediate alive across a collection, then releases it.
        std::size_t mark;
        {
            RootScope rs(vm);
            Handle tmp = rs.add(vm.alloc(std::make_unique<ListVal>()));
            vm.collectGarbage();
            CHECK(vm.arena().deref(tmp).kind() == ValueKind::List);  // survived while rooted
            mark = vm.liveCount();
        }
        vm.collectGarbage();                                   // rs gone -> tmp collectable
        CHECK(vm.liveCount() < mark);                          // the list the scope rooted is gone
    }
    {
        // A reference CYCLE is reclaimed by the mark-sweep collector once nothing roots it (a refcount
        // GC would leak this). Build a <-> b, drop both, collect, and confirm the live set returns.
        KiritoVM vm;
        vm.setGcEnabled(false);
        std::size_t base = vm.liveCount();
        {
            RootScope rs(vm);
            Handle a = rs.add(vm.alloc(std::make_unique<ListVal>()));
            Handle b = rs.add(vm.alloc(std::make_unique<ListVal>()));
            static_cast<ListVal&>(vm.arena().deref(a)).elems.push_back(b);
            static_cast<ListVal&>(vm.arena().deref(b)).elems.push_back(a);   // a <-> b cycle
            // a self-referencing list too (the degenerate cycle)
            Handle s = rs.add(vm.alloc(std::make_unique<ListVal>()));
            static_cast<ListVal&>(vm.arena().deref(s)).elems.push_back(s);
            CHECK(vm.liveCount() > base);                       // the cycle is currently live
        }
        vm.collectGarbage();
        CHECK(vm.liveCount() <= base);                          // cycle fully reclaimed, no leak
    }
    {
        // Allocation churn under a tight threshold must not grow the live set without bound — the
        // collector keeps up while a single rooted accumulator stays correct (operand-stack roots).
        KiritoVM vm;
        vm.setGcThreshold(128);
        Handle h = vm.runSource(
            "var keep = [1, 2, 3]\n"
            "var i = 0\n"
            "while i < 20000:\n"
            "    var junk = [i, i + 1, [i]]\n"
            "    i = i + 1\n"
            "keep[0] + keep[1] + keep[2]");
        CHECK(static_cast<const IntVal&>(vm.arena().deref(h)).value() == 6);
        CHECK(vm.liveCount() < 5000);                           // garbage did not pile up
    }

    // ============================================================================================
    // 3) The Analyzer from C++ (warnings as objects; the span of a compile error is in test_resolver.cpp).
    // ============================================================================================
    {
        // The Analyzer (non-fatal static pass) surfaces a representative warning set.
        CHECK(hasWarn(warn("var f = Function():\n    var unused = 5\n    return 1\n"),
                      "variable 'unused' is assigned but never used"));
        CHECK(hasWarn(warn("var x = 1\nx + 2\n"), "result of expression is unused"));
        CHECK(hasWarn(warn("var f = Function():\n    var x = 1\n    var x = 2\n    return x\n"),
                      "variable 'x' is re-declared in this block"));
        CHECK(hasWarn(warn("var f = Function():\n    return 1\n    var x = 2\n"), "unreachable code"));
        CHECK(hasWarn(warn("var x = 1\nx = x\n"), "self-assignment of 'x' has no effect"));
        // discard suppresses the unused-result warning; a clean program warns about nothing.
        CHECK(!hasWarn(warn("var x = 1\ndiscard x + 2\n"), "result of expression is unused"));
        CHECK(!hasWarn(warn("var f = Function():\n    var x = 5\n    return x\n"), "never used"));
    }

    // ============================================================================================
    // 4) serde from C++: a value graph with a SHARED ref AND a CYCLE through both codecs.
    // ============================================================================================
    {
        KiritoVM vm;
        // inner = [1, 2];  outer = [inner, inner, outer]  (shared inner + a self-reference)
        RootScope rs(vm);
        Handle inner = rs.add(vm.alloc(std::make_unique<ListVal>()));
        static_cast<ListVal&>(vm.arena().deref(inner)).elems = {vm.makeInt(1), vm.makeInt(2)};
        Handle outer = rs.add(vm.alloc(std::make_unique<ListVal>()));
        {
            auto& ov = static_cast<ListVal&>(vm.arena().deref(outer));
            ov.elems.push_back(inner);
            ov.elems.push_back(inner);   // same object twice -> a shared reference
            ov.elems.push_back(outer);   // self-reference -> a cycle
        }

        auto checkGraph = [&](Handle back) {
            auto& bv = static_cast<ListVal&>(vm.arena().deref(back));
            CHECK(bv.elems.size() == 3);
            CHECK(bv.elems[0] == bv.elems[1]);   // aliasing preserved
            CHECK(bv.elems[2] == back);          // cycle preserved
            auto& bi = static_cast<ListVal&>(vm.arena().deref(bv.elems[0]));
            CHECK(bi.elems.size() == 2);
            CHECK(static_cast<const IntVal&>(vm.arena().deref(bi.elems[0])).value() == 1);
            CHECK(static_cast<const IntVal&>(vm.arena().deref(bi.elems[1])).value() == 2);
        };

        checkGraph(serial::loads(vm, serial::dumps(vm, outer)));      // text codec
        checkGraph(dumpfmt::read(vm, dumpfmt::write(vm, outer)));     // binary codec
    }

    return RUN_TESTS();
}
