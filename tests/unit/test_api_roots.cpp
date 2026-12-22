// Handles and GC lifetime in the C++ embedding API (docs/pages/11-cpp-api.md, sections 3 and 15): Handle and its
// sentinel and hash, stale-handle detection, and every root kind the page lists (RootScope, AuxRoots,
// PinnedHandle, the self-pinning wrappers, Value::adopting, registerGlobal, NativeFunction captures, the raw
// pushTemp / pinHandle / pushAuxRoots primitives), each checked by collecting while the root is the only
// thing keeping a value alive. Why C++ and not a .ki golden: roots and handles exist only on the C++ side;
// a Kirito program cannot hold an unrooted handle, so it cannot show what a missing root does.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

bool alive(KiritoVM& vm, Handle h) {
    try {
        vm.arena().deref(h);
        return true;
    } catch (const KiritoError&) {
        return false;
    }
}

// A fresh, non-interned object nothing roots.
Handle fresh(KiritoVM& vm, const std::string& tag) { return vm.makeString("fresh-" + tag); }

void handleBasics() {
    KiritoVM vm;
    static_assert(sizeof(Handle) == 8 && std::is_trivially_copyable_v<Handle>);
    // The sentinel: generation 0 is never a live object's; slot 0 alone is.
    CHECK(Handle{} == Handle{} && Handle{}.generation == 0);
    CHECK(!alive(vm, Handle{}));
    CHECK_THROWS_MSG(vm.arena().deref(Handle{}), "dangling handle (stale generation)");
    CHECK(vm.none().generation != 0 && vm.makeInt(1).generation != 0);
    CHECK_THROWS_MSG(vm.arena().deref(Handle{0xFFFFFFFFu, 7}), "dangling handle (slot out of range)");
    // holds(h) answers whether deref(h) would succeed, without throwing.
    CHECK(!vm.arena().holds(Handle{}) && !vm.arena().holds(Handle{0xFFFFFFFFu, 7}) && vm.arena().holds(vm.none()));
    CHECK(!vm.arena().holds(Handle{vm.none().slot, vm.none().generation + 1}));
    // Equality is identity; interned values share a handle.
    RootScope rs(vm);
    Handle a = rs.add(vm.makeString("x")), b = rs.add(vm.makeString("x"));
    CHECK(a != b && Value(vm, a) == Value(vm, b));
    CHECK(vm.makeInt(256) == vm.makeInt(256) && vm.makeInt(-256) == vm.makeInt(-256));
    // std::hash<Handle>: usable as an unordered key; slot and generation both count.
    std::unordered_set<Handle> set{a, b, a};
    CHECK(set.size() == 2 && set.count(a) == 1);
    std::hash<Handle> hasher;
    CHECK(hasher(Handle{1, 1}) != hasher(Handle{1, 2}) && hasher(Handle{1, 1}) != hasher(Handle{2, 1}));
    CHECK(hasher(a) == hasher(Handle{a.slot, a.generation}));
    // Generations: a freed slot that is reused rejects the old handle and serves the new one.
    Handle old = fresh(vm, "old");
    const uint32_t slot = old.slot;
    vm.collectGarbage();
    CHECK(!alive(vm, old));
    Handle reused{};
    for (int i = 0; i < 100000 && reused.slot != slot; ++i) {
        Handle h = fresh(vm, std::to_string(i));
        if (h.slot == slot) reused = rs.add(h);
    }
    CHECK(reused.slot == slot && reused.generation != old.generation);
    CHECK(!alive(vm, old) && Value(vm, reused).asStringRef().rfind("fresh-", 0) == 0);
    CHECK(!vm.arena().holds(old) && vm.arena().holds(reused));
}

void rootScopeContract() {
    KiritoVM vm;
    // An unrooted local does not survive a collection; a rooted one does.
    Handle bare = fresh(vm, "bare");
    vm.collectGarbage();
    CHECK(!alive(vm, bare));
    {
        RootScope rs(vm);
        Handle kept = rs.add(fresh(vm, "kept"));
        CHECK(rs.add(kept) == kept);                                    // add returns its argument
        vm.collectGarbage();
        vm.minorCollect();
        CHECK(alive(vm, kept));
        // addAll roots every handle of the vector, also handles added twice.
        std::vector<Handle> many;
        for (int i = 0; i < 50; ++i) many.push_back(fresh(vm, std::to_string(i)));
        rs.addAll(many);
        rs.addAll({});
        vm.collectGarbage();
        bool all = true;
        for (Handle h : many) all = all && alive(vm, h);
        CHECK(all);
        bare = kept;
    }
    vm.collectGarbage();
    CHECK(!alive(vm, bare));                                           // the scope's end dropped it
    // Nested scopes: the inner one's handles go with it, the outer's stay.
    {
        RootScope outer(vm);
        Handle o = outer.add(fresh(vm, "outer"));
        Handle i;
        {
            RootScope inner(vm);
            i = inner.add(fresh(vm, "inner"));
            vm.collectGarbage();
            CHECK(alive(vm, o) && alive(vm, i));
        }
        vm.collectGarbage();
        CHECK(alive(vm, o) && !alive(vm, i));
        // After an inner scope ended, the outer one is the innermost again and may be added to.
        Handle later = outer.add(fresh(vm, "later"));
        vm.collectGarbage();
        CHECK(alive(vm, later));
    }
    // A scope unwound by an exception drops its roots; the next scope starts clean.
    const std::size_t mark = vm.tempMark();
    try {
        RootScope rs(vm);
        rs.add(fresh(vm, "thrown"));
        throw KiritoError("unwind");
    } catch (const KiritoError&) {
    }
    CHECK(vm.tempMark() == mark);
}

void rawRootPrimitives() {
    KiritoVM vm;
    // pushTemp / tempMark / popTempTo: what RootScope is made of.
    const std::size_t mark = vm.tempMark();
    Handle t1 = fresh(vm, "t1");
    vm.pushTemp(t1);
    Handle t2 = fresh(vm, "t2");
    vm.pushTemp(t2);
    CHECK(vm.tempMark() == mark + 2);
    vm.collectGarbage();
    CHECK(alive(vm, t1) && alive(vm, t2));
    vm.popTempTo(mark + 1);
    vm.collectGarbage();
    CHECK(alive(vm, t1) && !alive(vm, t2));
    vm.popTempTo(mark);
    vm.collectGarbage();
    CHECK(!alive(vm, t1));
    // pinHandle / unpinHandle are reference-counted; unpinning a handle that is not pinned is a no-op.
    Handle p = fresh(vm, "pinned");
    vm.pinHandle(p);
    vm.pinHandle(p);
    vm.unpinHandle(p);
    vm.collectGarbage();
    CHECK(alive(vm, p));                                               // one pin left
    vm.unpinHandle(p);
    vm.unpinHandle(p);                                                 // extra unpin: ignored
    vm.unpinHandle(Handle{});
    vm.collectGarbage();
    CHECK(!alive(vm, p));
    // pushAuxRoots: the vector is read at each collection, so later writes to it count.
    std::vector<Handle> region(2);
    vm.pushAuxRoots(&region);
    const std::size_t auxMark = vm.auxRootMark();
    region[0] = fresh(vm, "aux0");
    region[1] = fresh(vm, "aux1");
    vm.collectGarbage();
    CHECK(alive(vm, region[0]) && alive(vm, region[1]));
    Handle dropped = region[1];
    region.pop_back();
    vm.collectGarbage();
    CHECK(alive(vm, region[0]) && !alive(vm, dropped));
    std::vector<Handle> second{fresh(vm, "second")};
    vm.pushAuxRoots(&second);
    CHECK(vm.auxRootMark() == auxMark + 1);
    vm.popAuxRoots();
    vm.collectGarbage();
    CHECK(!alive(vm, second[0]));
    vm.popAuxRootsTo(auxMark - 1);
    vm.collectGarbage();
    CHECK(!alive(vm, region[0]));
}

void auxRootsContract() {
    KiritoVM vm;
    Handle kept;
    {
        AuxRoots<3> roots(vm);
        CHECK(roots[0] == Handle{} && roots[2] == Handle{});           // slots start empty
        // A slot past the end is reported, not written into memory beyond the slots.
        CHECK_THROWS_MSG(roots[3], "AuxRoots: slot 3 is out of range for 3 slots");
        CHECK_THROWS_MSG(roots[SIZE_MAX], ("AuxRoots: slot " + std::to_string(SIZE_MAX) + " is out of range").c_str());
        // A slot written from inside a callback with its own RootScope (the documented use).
        auto callback = [&roots, &vm](int i) {
            RootScope inner(vm);
            Handle h = inner.add(fresh(vm, "best" + std::to_string(i)));
            roots[0] = h;
        };
        for (int i = 0; i < 5; ++i) callback(i);
        vm.collectGarbage();
        CHECK(Value(vm, roots[0]).asStringRef() == "fresh-best4");
        roots[2] = fresh(vm, "third");
        vm.minorCollect();
        CHECK(alive(vm, roots[2]));
        kept = roots[0];
    }
    vm.collectGarbage();
    CHECK(!alive(vm, kept));
    {   // A single slot, and a failed access inside a scope leaves the registration balanced.
        AuxRoots<1> one(vm);
        try {
            one[1] = vm.none();
            CHECK(false);
        } catch (const KiritoError&) {
        }
        one[0] = kept = fresh(vm, "one");
        vm.collectGarbage();
        CHECK(alive(vm, kept));
    }
    vm.collectGarbage();
    CHECK(!alive(vm, kept));
}

void pinnedHandleContract() {
    KiritoVM vm;
    // Constructed from a Value view; holds the object across many collections.
    Handle h = vm.runSource("[\"payload\"]\n");
    PinnedHandle fromValue(Value(vm, h));
    vm.setGcThreshold(1);
    for (int i = 0; i < 30; ++i) vm.runSource("var junk = [1, 2, 3]\n");
    vm.collectGarbage();
    CHECK(fromValue.pinned() && fromValue.handle() == h && static_cast<Handle>(fromValue) == h);
    CHECK(fromValue.value().str() == "['payload']" && &fromValue.vm() == &vm);
    // Copies pin independently; the object lives until the last one goes.
    PinnedHandle a(vm, fresh(vm, "shared"));
    {
        PinnedHandle b = a;
        a.reset();
        a.reset();                                                     // idempotent
        CHECK(!a.pinned());
        vm.collectGarbage();
        CHECK(alive(vm, b.handle()));
        a = b;                                                         // copy-assign re-pins
        const PinnedHandle& self = b;
        b = self;                                                      // self-assignment keeps the pin
    }
    vm.collectGarbage();
    CHECK(a.pinned() && alive(vm, a.handle()));
    // A move transfers the pin; the source is empty.
    PinnedHandle moved(std::move(a));
    CHECK(moved.pinned() && !a.pinned());
    vm.collectGarbage();
    CHECK(alive(vm, moved.handle()));
    Handle last = moved.handle();
    moved = PinnedHandle();                                            // move-assigning an empty one releases
    vm.collectGarbage();
    CHECK(!alive(vm, last));
    // Pinning a stale handle does not resurrect anything: the pin holds a handle no read accepts.
    Handle gone = fresh(vm, "gone");
    vm.collectGarbage();
    PinnedHandle stale(vm, gone);
    CHECK_THROWS_MSG(stale.value().str(), "dangling handle (stale generation)");
    // In a std::vector: growth moves elements, every pin stays balanced.
    std::vector<PinnedHandle> keep;
    for (int i = 0; i < 64; ++i) keep.emplace_back(vm, fresh(vm, std::to_string(i)));
    vm.collectGarbage();
    bool all = true;
    for (const auto& p : keep) all = all && p.value().asStringRef().rfind("fresh-", 0) == 0;
    CHECK(all);
    vm.setGcThreshold(100000);
}

// An empty PinnedHandle (default-constructed, reset or moved from) used to give value() and vm() a reference
// bound through a null VM pointer (undefined behaviour). They must report the misuse instead, like an empty Value.
void anEmptyPinnedHandleReportsInsteadOfDereferencingNull() {
    KiritoVM vm;
    PinnedHandle empty;
    CHECK(!empty.pinned() && empty.handle() == Handle{});
    CHECK_THROWS_MSG(empty.value(), "empty PinnedHandle (no VM)");
    CHECK_THROWS_MSG(empty.vm(), "empty PinnedHandle (no VM)");
    PinnedHandle full(vm, vm.makeString("x"));
    full.reset();
    CHECK_THROWS_MSG(full.value(), "empty PinnedHandle (no VM)");
    PinnedHandle src(vm, vm.makeString("y"));
    PinnedHandle dst(std::move(src));
    CHECK_THROWS_MSG(src.value(), "empty PinnedHandle (no VM)");
    CHECK(dst.value().asStringRef() == "y");
}

void wrapperPinsAndViews() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    // A freshly built wrapper pins itself; its copies share the pin, the last copy releases it.
    Handle h;
    {
        std::vector<Value> stored;
        {
            String s(vm, "stored in a vector");
            h = s.handle();
            stored.push_back(s);
        }
        vm.runSource("var churn = []\nfor i in range(20):\n    churn.append(String(i))\n");
        vm.collectGarbage();
        CHECK(alive(vm, h) && stored[0].asStringRef() == "stored in a vector");
    }
    vm.collectGarbage();
    CHECK(!alive(vm, h));
    // A view does not pin: a view of a fresh handle is not a root.
    Handle viewed = fresh(vm, "viewed");
    Value view(vm, viewed);
    vm.collectGarbage();
    CHECK(!alive(vm, view.handle()));
    // Value::adopting does.
    Value adopted = Value::adopting(vm, fresh(vm, "adopted"));
    vm.collectGarbage();
    CHECK(adopted.asStringRef() == "fresh-adopted");
    // So do the results of operators, call, getAttr, at, pop and the elements of items().
    Value fn(vm, vm.runSource("Function(): return [String(7)]\n"));
    vm.registerGlobal("keepFn", fn);
    Value result = fn.call({});
    Value attr = Value(vm, "abc").getAttr("upper");
    Value at = Value(vm, "xyz").at(1);
    Value sum = Value(vm, 1.5) + Value(vm, 2.0);
    vm.collectGarbage();
    CHECK(result.str() == "['7']" && attr.call({}).asStringRef() == "ABC" && at.asStringRef() == "y");
    CHECK(sum.asFloat() == 3.5);
    vm.setGcThreshold(100000);
}

void otherRootsOfTheRootingTable() {
    KiritoVM vm;
    // registerGlobal keeps its value alive.
    Handle g = fresh(vm, "global");
    vm.registerGlobal("g", g);
    vm.collectGarbage();
    CHECK(alive(vm, g));
    // A NativeFunction's captures and signature defaults are its children.
    Handle captured = fresh(vm, "captured");
    Handle dflt;
    Handle fnH;
    {
        RootScope rs(vm);
        rs.add(captured);
        dflt = rs.add(fresh(vm, "default"));
        fnH = vm.alloc(std::make_unique<NativeFunction>(
            "f", std::vector<NativeParam>{{"x", "String", dflt}}, "String",
            [](KiritoVM&, std::span<const Handle> a) -> Handle { return a[0]; }, std::vector<Handle>{captured}));
        vm.registerGlobal("f", fnH);
    }
    vm.collectGarbage();
    CHECK(alive(vm, captured) && alive(vm, dflt));
    CHECK(vm.stringify(vm.runSource("f()\n")) == "fresh-default");
    // Rebinding the global drops the function and with it what only it held.
    vm.registerGlobal("f", vm.none());
    vm.collectGarbage();
    CHECK(!alive(vm, fnH) && !alive(vm, captured) && !alive(vm, dflt));
}

// A native type that stores handles: children() reports them, and gcWriteBarrier records a store into an old
// object, so a young value stored there survives a minor collection.
struct Box : NativeClass<Box> {
    static constexpr const char* kTypeName = "Box";
    Handle value;
    explicit Box(Handle v) : value(v) {}
    void children(std::vector<Handle>& out) const override { out.push_back(value); }
    void store(KiritoVM& vm, Handle v) {
        gcWriteBarrier(vm.arena(), this, v);
        value = v;
    }
};

void writeBarrierOfANativeType() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle boxH = rs.add(vm.alloc(std::make_unique<Box>(fresh(vm, "initial"))));
    vm.collectGarbage();                                               // the box is old now
    CHECK(vm.stringify(static_cast<Box&>(vm.arena().deref(boxH)).value) == "fresh-initial");
    for (int i = 0; i < 20; ++i) {
        Handle young = fresh(vm, "young" + std::to_string(i));
        static_cast<Box&>(vm.arena().deref(boxH)).store(vm, young);
        vm.minorCollect();
        CHECK(alive(vm, static_cast<Box&>(vm.arena().deref(boxH)).value));
    }
    vm.collectGarbage();
    CHECK(vm.stringify(static_cast<Box&>(vm.arena().deref(boxH)).value) == "fresh-young19");
    // The built-in containers' raw mutators carry the barrier themselves.
    Handle listH = rs.add(vm.runSource("[]\n"));
    Handle dictH = rs.add(vm.runSource("{}\n"));
    Handle setH = rs.add(vm.runSource("Set()\n"));
    vm.collectGarbage();
    auto& list = static_cast<ListVal&>(vm.arena().deref(listH));
    list.append(vm.arena(), fresh(vm, "l"));
    static_cast<DictVal&>(vm.arena().deref(dictH)).set(vm.arena(), vm.makeInt(1), fresh(vm, "d"));
    static_cast<SetVal&>(vm.arena().deref(setH)).add(vm.arena(), fresh(vm, "s"));
    vm.minorCollect();
    CHECK(vm.stringify(listH) == "['fresh-l']" && vm.stringify(dictH) == "{1: 'fresh-d'}");
    CHECK(vm.stringify(setH) == "{'fresh-s'}");
}

// Several VMs: the roots of one never keep anything of another alive, and either may be destroyed first.
void rootsArePerVm() {
    auto a = std::make_unique<KiritoVM>();
    KiritoVM b;
    PinnedHandle inB(b, b.makeString("b's"));
    {
        RootScope ra(*a);
        ra.add(a->makeString("a's"));
        b.collectGarbage();
        CHECK(inB.value().asStringRef() == "b's");
    }
    a.reset();                                                         // destroying `a` leaves `b` intact
    b.collectGarbage();
    CHECK(inB.value().asStringRef() == "b's");
}


// Misused auxiliary-root pops fail loudly instead of popping an empty vector (undefined behaviour) or growing the
// stack with null regions the collector would read. A failed pop changes nothing. (AuxRoots destroyed out of reverse
// order is an assert, like RootScope's innermost rule; this framework has no death tests, so only the correct nesting
// is exercised here.)
void auxRootPopsAreChecked() {
    KiritoVM vm;
    const std::size_t base = vm.auxRootMark();
    const std::string above = "popAuxRootsTo: mark " + std::to_string(base + 1) + " is above the " + std::to_string(base) +
                              " registered auxiliary root regions";
    CHECK_THROWS_MSG(vm.popAuxRootsTo(base + 1), above.c_str());
    CHECK(vm.auxRootMark() == base);
    std::vector<Handle> region{vm.makeString("kept")};
    vm.pushAuxRoots(&region);
    CHECK_THROWS_MSG(vm.popAuxRootsTo(SIZE_MAX), "is above the");
    CHECK(vm.auxRootMark() == base + 1);
    vm.collectGarbage();
    CHECK(vm.stringify(region[0]) == "kept");                         // the failed pop left the region registered
    vm.popAuxRootsTo(base + 1);                                       // a mark equal to the height pops nothing
    CHECK(vm.auxRootMark() == base + 1);
    vm.popAuxRoots();
    vm.popAuxRootsTo(base);
    while (vm.auxRootMark() > 0) vm.popAuxRoots();                    // drop whatever the VM itself registered
    CHECK_THROWS_MSG(vm.popAuxRoots(), "popAuxRoots: no auxiliary root region is registered");
    CHECK(vm.auxRootMark() == 0);
    // Nested AuxRoots destroyed in reverse order of construction (the only allowed order) keep working.
    {
        AuxRoots<1> outer(vm);
        outer[0] = vm.makeString("outer");
        {
            AuxRoots<2> inner(vm);
            inner[1] = vm.makeString("inner");
            vm.collectGarbage();
            CHECK(vm.stringify(inner[1]) == "inner" && vm.auxRootMark() == 2);
        }
        vm.collectGarbage();
        CHECK(vm.stringify(outer[0]) == "outer" && vm.auxRootMark() == 1);
    }
    CHECK(vm.auxRootMark() == 0);
    CHECK(vm.stringify(vm.runSource("[1, 2][-1]\n")) == "2");         // the VM still runs with an empty stack
}

}  // namespace

int main() {
    handleBasics();
    rootScopeContract();
    rawRootPrimitives();
    auxRootsContract();
    auxRootPopsAreChecked();
    pinnedHandleContract();
    anEmptyPinnedHandleReportsInsteadOfDereferencingNull();
    wrapperPinsAndViews();
    otherRootsOfTheRootingTable();
    writeBarrierOfANativeType();
    rootsArePerVm();
    return RUN_TESTS();
}
