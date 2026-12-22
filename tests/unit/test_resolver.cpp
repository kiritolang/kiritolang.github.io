// The resolver seen from the embedding API: names accumulate across runRepl lines, a registerGlobal name
// resolves, and a compile error's KiritoError carries its span. C++ because those are C++ calls and fields.
// The resolution rules themselves (what is an error, what must resolve) are the golden
// tests/scripts/names_are_resolved_before_the_program_runs.ki.
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    // === REPL: bindings accumulate across lines; later lines resolve earlier names ===
    {
        KiritoVM vm;
        vm.runRepl("var counter = 41");
        vm.runRepl("counter = counter + 1");   // references counter from the prior line
        CHECK(vm.stringify(vm.runRepl("counter")) == "42");
        // An unknown name on a later line is a compile error of that line alone; the earlier bindings stay.
        CHECK_THROWS_MSG(vm.runRepl("counter + missing"), "name 'missing' is not defined");
        CHECK(vm.stringify(vm.runRepl("counter")) == "42");
    }

    // === embedder-registered globals resolve ===
    {
        KiritoVM vm;
        vm.registerGlobal("injected", vm.makeInt(42));
        CHECK(vm.stringify(vm.runSource("injected + 1")) == "43");
    }

    // === the error carries a location (line/col) ===
    {
        KiritoVM vm;
        try { vm.runSource("var a = 1\nvar b = bad_name\n"); CHECK(false); }
        catch (const KiritoError& e) {
            CHECK(std::string(e.what()).find("bad_name") != std::string::npos);
            CHECK(e.span.line == 2 && e.span.col == 9 && e.file == "<main>");
        }
    }

    return RUN_TESTS();
}
