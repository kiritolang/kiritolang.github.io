// KiritoVM::setArgs: what it sets is arglist, element for element, and a later call replaces it for the next run.
// C++ because setArgs is the embedding API; `ki` calls it once per process. Imports, arglist and argmain as a
// program sees them are tests/scripts/imports_cache_modules_and_refuse_cycles.ki and
// cli_arguments_belong_to_the_script.ki.
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    KiritoVM vm;
    CHECK(vm.stringify(vm.runSource("arglist")) == "[]");
    vm.setArgs({"a b c", "", "café", "007", "--flag"});
    CHECK(vm.stringify(vm.runSource("arglist")) == "['a b c', '', 'café', '007', '--flag']");
    CHECK(vm.stringify(vm.runSource("type(arglist[3])")) == "String");
    vm.setArgs({"only"});
    CHECK(vm.stringify(vm.runSource("arglist")) == "['only']");
    vm.setArgs({});
    CHECK(vm.stringify(vm.runSource("arglist")) == "[]");
    CHECK(vm.stringify(vm.runSource("argmain")) == "True");
    return RUN_TESTS();
}
