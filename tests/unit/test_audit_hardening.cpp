// The deep hardening audit's one fix that only the C++ API can reach: List(vm, std::vector<Handle>) roots the
// elements it is given across its own allocation (a program never builds a List from C++ handles). Run it under
// AddressSanitizer: a missed root shows as a use after free. The fixes a program can reach are
// tests/scripts/audit_hardening_regressions.ki, containers_changed_by_their_own_keys_soak.ki and
// gc_fresh_elements_survive_callbacks_soak.ki.
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    std::vector<Handle> hs;
    RootScope rs(vm);
    for (int i = 0; i < 32; ++i) hs.push_back(rs.add(vm.makeString("elem-" + std::to_string(i))));
    List built(vm, hs);   // its own allocation collects: the elements must survive it
    vm.collectGarbage();
    CHECK(built.size() == 32);
    CHECK(vm.stringify(built[0]) == "elem-0");
    CHECK(vm.stringify(built[31]) == "elem-31");
    return RUN_TESTS();
}
