// The object arena and the per-thread block pool: None interned, a stale Handle rejected, two VMs with separate
// arenas, pooled blocks returned when the last VM of a thread goes. C++ because handles, arenas and the pool have no
// Kirito surface.
#include <memory>
#include <thread>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    KiritoVM vm;

    // None is interned and behaves correctly through the arena.
    Handle n = vm.none();
    CHECK(vm.arena().deref(n).kind() == ValueKind::None);
    CHECK(vm.arena().deref(n).truthy() == false);
    CHECK(vm.stringify(n) == "None");

    // A handle that names no live slot is rejected, not silently dereferenced.
    CHECK_THROWS_MSG(vm.arena().deref(Handle{999, 0}), "dangling handle");

    // Two VMs are fully independent — each owns its own arena.
    KiritoVM vm2;
    CHECK(vm2.stringify(vm2.none()) == "None");
    CHECK(vm.stringify(vm.none()) == "None");

#ifndef KIRITO_SANITIZER_BUILD   // a sanitizer build has no pool
    // A thread's recycled blocks are returned when its LAST VM is destroyed, in whatever order, not by a
    // thread-exit destructor (those can see freed storage on MinGW). C++: the pool has no Kirito surface.
    std::thread([] {
        auto cached = [] { for (pool::FreeBlock* b : pool::tls.lists) if (b) return true; return false; };
        auto outer = std::make_unique<KiritoVM>();
        auto inner = std::make_unique<KiritoVM>();
        inner->runSource("var xs = []\nfor i in range(5000):\n xs = [i + 1000]");
        CHECK(KiritoVM::activeVM() == inner.get());
        outer.reset();
        CHECK(KiritoVM::activeVM() == inner.get());
        CHECK(cached());        // still in use by the remaining VM
        inner.reset();
        CHECK(KiritoVM::activeVM() == nullptr);
        CHECK(!cached());
    }).join();
#endif
    return RUN_TESTS();
}
