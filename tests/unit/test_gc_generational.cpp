// Generational GC mechanics, asserted directly through the arena/VM API. The generational collector
// (young/old generations, cheap minor + full major collection, a write barrier + remembered set for
// old->young edges) must reclaim churn cheaply WITHOUT ever freeing a still-reachable young object —
// a missed write barrier is a use-after-free. These tests pin the mechanics; the .ki golden +
// adversarial suites and the ASan/gc-every-alloc soak are the end-to-end barrier-completeness proof.
// C++ because each case collects by hand (minorCollect) or reads the generations, counters or a bare handle,
// none of which a program can see. Programs that make old containers gain young values are
// tests/scripts/gc_old_containers_keep_young_values_soak.ki and gc_fresh_elements_survive_callbacks_soak.ki.
#include <algorithm>
#include <memory>
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    // ===== a fresh alloc is YOUNG; a rooted survivor is PROMOTED; the nursery empties on a minor =====
    {
        KiritoVM vm;
        vm.setGcEnabled(false);                 // drive collection manually
        Handle h = vm.makeString("keep");
        vm.pinHandle(h);                        // root it
        CHECK(vm.youngCount() >= 1);            // h (and construction objects) are young
        vm.minorCollect();                      // h survives -> promoted to old
        CHECK(vm.youngCount() == 0);            // kPromoteAge==1: every survivor promoted, nursery empty
        CHECK(vm.stringify(h) == "keep");       // still alive and correct
        vm.unpinHandle(h);
    }

    // ===== an unrooted young object is reclaimed by a minor =====
    {
        KiritoVM vm;
        vm.setGcEnabled(false);
        Handle tmp = vm.makeString("garbage");  // a bare Handle is NOT a GC root
        vm.minorCollect();
        CHECK_THROWS_MSG(vm.arena().deref(tmp), "dangling handle");    // reclaimed -> stale generation
    }

    // ===== minor isolation: an old object is neither marked-dead nor swept by a minor =====
    {
        KiritoVM vm;
        vm.setGcEnabled(false);
        Handle h = vm.makeString("old");
        vm.pinHandle(h);
        vm.minorCollect();                      // promote h to old
        vm.unpinHandle(h);                      // h is now unreachable, but OLD
        vm.minorCollect();                      // a minor does NOT touch the old generation
        CHECK(vm.stringify(h) == "old");        // still alive (floating old garbage)
        vm.collectGarbage();                    // a MAJOR reclaims it
        CHECK_THROWS_MSG(vm.arena().deref(h), "dangling handle");
    }

    // ===== WRITE BARRIER, one focused test per mutable container type: an OLD container gains a YOUNG
    // value reachable ONLY through it; a minor must keep that value alive (the barrier's core promise).
    // The pushed value's temporary wrapper unpins immediately, so the container is its sole referent. =====
    {
        KiritoVM vm;
        vm.setGcEnabled(false);
        List xs(vm, {});
        vm.minorCollect();                      // promote the list to old
        xs.push(Value(vm, 918273));             // barriered store; 918273 is not an interned small int
        vm.minorCollect();                      // the young Integer survives only if xs was remembered
        CHECK(xs.size() == 1 && xs[0].asInt() == 918273);
    }
    {
        KiritoVM vm;
        vm.setGcEnabled(false);
        Dict d(vm, {});
        vm.minorCollect();                      // old
        d.set(Value(vm, "k"), Value(vm, 654321));
        vm.minorCollect();
        CHECK(d.at(Value(vm, "k")).asInt() == 654321);
    }
    {
        KiritoVM vm;
        vm.setGcEnabled(false);
        Set s(vm, {});
        vm.minorCollect();                      // old
        s.add(Value(vm, 777001));
        vm.minorCollect();
        CHECK(s.contains(777001));
    }

    {
        // List::set (setElem) — the overwrite path, distinct from push's append.
        KiritoVM vm;
        vm.setGcEnabled(false);
        List xs(vm, {0});
        vm.minorCollect();                      // old
        xs.set(0, Value(vm, 313373));           // barriered element overwrite
        vm.minorCollect();
        CHECK(xs[0].asInt() == 313373);
    }
    {
        // The C++ API's setAttr, which routes through InstanceValue::setAttr — the same barrier the
        // interpreter uses, reached from a host instead. (v1.15 A05-1 moved it onto the caller's arena.)
        KiritoVM vm;
        vm.setGcEnabled(false);
        // A host holds the instance the documented way — a PinnedHandle, the owning GC root.
        PinnedHandle inst(vm, vm.runSource("class B:\n    var _init_ = Function(self): self.v = 0\nB()"));
        Value box(vm, inst.value());
        vm.minorCollect();
        vm.minorCollect();                      // the instance is old now
        box.setAttr("v", Value(vm, "young attribute value"));
        vm.minorCollect();                      // the young String survives only if the barrier fired
        CHECK(box.getAttr("v").asString() == "young attribute value");
    }

    // ===== kPromoteAge==1 trap: a young object referenced ONLY by an old object survives REPEATED
    // minors (guards the remembered-set clear/coupling — after promotion the edge is old->old). =====
    {
        KiritoVM vm;
        vm.setGcEnabled(false);
        List xs(vm, {});
        vm.minorCollect();                      // xs old
        xs.push(Value(vm, 424242));
        vm.minorCollect();                      // value promoted (survived via the remembered set)
        vm.minorCollect();                      // value now old, still reachable from xs
        vm.minorCollect();
        CHECK(xs[0].asInt() == 424242);
    }

    // ===== roots keep young alive across a minor: RootScope, pinHandle, interned small ints =====
    {
        KiritoVM vm;
        vm.setGcEnabled(false);
        RootScope rs(vm);
        Handle a = rs.add(vm.makeString("rooted"));
        vm.minorCollect();
        CHECK(vm.stringify(a) == "rooted");     // RootScope kept it
        // interned small ints are permanent roots and survive both collectors
        Handle five = vm.makeInt(5);
        vm.minorCollect();
        vm.collectGarbage();
        CHECK(vm.stringify(five) == "5");
    }

    // ===== dangling-handle diagnostic surfaces sooner under frequent minors (the embedder failure
    // mode): a mis-rooted bare handle dereffed after a collection throws the catchable stale-gen error. =====
    {
        KiritoVM vm;
        vm.setGcThreshold(1);
        Handle h = vm.makeString("ephemeral");  // deliberately NOT rooted
        for (int i = 0; i < 40; ++i) vm.makeString("churn");  // force minors
        bool threw = false;
        try { (void)vm.arena().deref(h); } catch (const KiritoError& e) {
            threw = true;
            CHECK(std::string(e.what()).find("dangling handle") != std::string::npos);
        }
        CHECK(threw);
    }

    // ===== GcPauseScope suspends BOTH minor and major collection for its lifetime =====
    {
        KiritoVM vm;
        vm.setGcThreshold(1);                   // would collect on every alloc if enabled
        {
            GcPauseScope pause(vm);
            Handle keep = vm.makeString("survives");
            for (int i = 0; i < 200; ++i) vm.makeString("junk");
            CHECK(vm.stringify(keep) == "survives");   // nothing collected while paused
        }
        CHECK(vm.gcEnabled());
    }

    // ===== the counters: churn drives many cheap minors and rare majors (the --gc-stats yardstick) =====
    {
        KiritoVM vm;
        vm.setGcThreshold(1000);
        vm.runSource(R"(
var i = 0
while i < 200000:
    var x = [i, i * 2]
    i = i + 1
)");
        CHECK(vm.gcMinorCount() > 0);
        CHECK(vm.gcMajorCount() > 0);
        CHECK(vm.gcMinorCount() > vm.gcMajorCount());   // minors are the frequent, cheap collection
        CHECK(vm.liveCount() < 5000);                   // churn reclaimed; live set stays tiny
    }

    // ===== payload bytes trigger collections: a few huge values never reach the object-count threshold =====
    // 64 discarded 8 MB matrices are 64 allocations, far below the minor nursery; before payload bytes counted,
    // all 64 stayed allocated (512 MB). The kNurseryBytes (32 MB) trigger keeps at most a handful live.
    auto liveMatrices = [](KiritoVM& vm) {
        std::size_t n = 0;
        vm.arena().forEachLive([&](Object& o) { if (dynamic_cast<MatrixVal*>(&o)) ++n; });
        return n;
    };
    {
        KiritoVM vm;
        std::size_t most = 0;
        for (int i = 0; i < 64; ++i) {
            (void)vm.alloc(std::make_unique<MatrixVal>(1000, 1000));
            most = std::max(most, liveMatrices(vm));
        }
        CHECK(vm.gcMinorCount() >= 8);
        CHECK(most <= 5);
    }
    // The same when each matrix lives long enough to be promoted, as `m = matrix.zeros(...)` in a loop does: the
    // previous one is still referenced when the next is allocated, so the minor that allocation triggers
    // promotes it, and only a major frees old garbage. The bytes minors promote must bring one about (budget: the
    // live payload, at least kMajorBytesFloor).
    {
        KiritoVM vm;
        std::size_t most = 0;
        Handle previous{};
        for (int i = 0; i < 64; ++i) {
            Handle m = vm.alloc(std::make_unique<MatrixVal>(1000, 1000));   // 8 MB: a minor every 4 of them
            vm.pinHandle(m);
            if (previous.slot) vm.unpinHandle(previous);
            previous = m;
            most = std::max(most, liveMatrices(vm));
        }
        CHECK(vm.gcMajorCount() >= 1);         // 16 minors promote 8 MB each: the 64 MB floor is reached once
        CHECK(most <= 20);
    }
    // Growth in place counts like an allocation: an old List extended by 8 MB and dropped, 64 times, with no
    // allocation in between (one existing element appended again and again), is reclaimed at the safe point
    // collectIfDue() that List.extend ends with.
    {
        KiritoVM vm;
        Handle one = vm.makeInt(1);
        std::size_t mostBytes = 0;
        for (int i = 0; i < 64; ++i) {
            Handle h = vm.alloc(std::make_unique<ListVal>());
            vm.pinHandle(h);
            vm.minorCollect();                  // the empty list is old now: its growth is old growth
            auto& list = static_cast<ListVal&>(vm.arena().deref(h));
            for (int k = 0; k < (1 << 20); ++k) list.append(vm.arena(), one);
            vm.unpinHandle(h);
            vm.collectIfDue();
            std::size_t bytes = 0;
            vm.arena().forEachLive([&](Object& o) { if (dynamic_cast<ListVal*>(&o)) bytes += o.nativeBytes(); });
            mostBytes = std::max(mostBytes, bytes);
        }
        CHECK(vm.gcMajorCount() >= 4);
        CHECK(mostBytes < (std::size_t{256} << 20));
    }

    // A pinned threshold (the --gc-threshold soak) keeps the payload trigger, and a paused GC ignores it.
    {
        KiritoVM vm;
        vm.setGcThreshold(1000000);
        for (int i = 0; i < 64; ++i) (void)vm.alloc(std::make_unique<MatrixVal>(1000, 1000));
        CHECK(liveMatrices(vm) <= 5);
        GcPauseScope pause(vm);
        const std::size_t before = vm.gcMinorCount() + vm.gcMajorCount();
        for (int i = 0; i < 8; ++i) (void)vm.alloc(std::make_unique<MatrixVal>(1000, 1000));
        CHECK(vm.gcMinorCount() + vm.gcMajorCount() == before);
    }

    return RUN_TESTS();
}
