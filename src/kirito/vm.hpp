#ifndef KIRITO_VM_HPP
#define KIRITO_VM_HPP

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "fum/unordered_map.hpp"
#include "fum/unordered_set.hpp"
#include "arena.hpp"
#include "builtins.hpp"
#include "environment.hpp"
#include "handle.hpp"
#include "object.hpp"

namespace kirito {

namespace ast { struct Program; }
class NativeModule;
class KiritoDispatcher;  // multiprocessing coordinator (dispatcher.hpp); a bare VM has none
struct Proto;            // a compiled body (bytecode.hpp); the optional second execution engine

struct RootScope;
template <std::size_t N> class AuxRoots;

// One KiritoVM == one fully-encapsulated Kirito process. It owns the whole process state by
// composing its sub-objects: the value arena, the global (built-ins) environment, and interned
// singletons. No global/static mutable state, so independent VMs never interfere.
class KiritoVM {
public:
    KiritoVM() : KiritoVM(ObjectArena::randomHashSeed()) {}
    // A fixed Dict/Set bucket seed (ObjectArena::hashSeed), to reproduce a bucket layout when debugging.
    explicit KiritoVM(std::uint64_t hashSeed) : arena_(hashSeed) {
        // Publish self as the thread's active VM so const/no-arg protocol slots (Object::hash,
        // Object::equals) can reach interpreter services when the value is a user-class instance
        // (`_hash_`, `_eq_`). The share-nothing rule — one OS thread per VM at a time — makes this
        // safe: the pointer is scoped to whichever VM most recently entered on this thread.
        olderActive_ = activeHead_;
        activeHead_ = this;
        tempRoots_.reserve(1024);  // avoid reallocation churn on the hot RootScope path
        none_ = arena_.alloc(std::make_unique<NoneVal>());
        ellipsis_ = arena_.alloc(std::make_unique<EllipsisVal>());
        true_ = arena_.alloc(std::make_unique<BoolVal>(true));
        false_ = arena_.alloc(std::make_unique<BoolVal>(false));
        // A distinct sentinel marking an as-yet-unwritten slot-addressed local. Never reaches Kirito
        // code: LoadLocal/AssignLocal detect it and fall back to a name lookup. Kept as a GC root.
        undefined_ = arena_.alloc(std::make_unique<NoneVal>());
        global_ = arena_.alloc(std::make_unique<EnvValue>());
        smallInts_.reserve(kSmallIntHi - kSmallIntLo + 1);
        for (int64_t v = kSmallIntLo; v <= kSmallIntHi; ++v)
            smallInts_.push_back(arena_.alloc(std::make_unique<IntVal>(v)));
        installBuiltins();
        installStandardLibrary();
        buildBuiltinIndex();  // freeze the global/builtin scope into a name->slot table for LoadGlobal
    }

    ObjectArena& arena() { return arena_; }
    const ObjectArena& arena() const { return arena_; }

    // The GC-aware allocator: every Kirito value flows through here, so a collection can be
    // triggered (before the new object exists) when allocation pressure crosses the threshold.
    // Generational cadence: crossing the threshold runs a cheap MINOR (nursery) collection; every
    // kMajorEveryMinors-th collection is instead a full MAJOR, which reclaims old-generation garbage
    // and old-spanning dead cycles a minor leaves floating. An explicit collectGarbage() is a major.
    //
    // Payload bytes (Object::nativeBytes: a Matrix's data, a String's text) are a second pressure beside the
    // object count, since one object can own hundreds of megabytes: a minor is also due once kNurseryBytes
    // of payload has been allocated since the last collection, and a major once the payload minors promoted
    // to the old generation, or that old values grew by in place (a List appended to, a BytesIO written:
    // ObjectArena::notePayloadGrowth), reaches the bytes the last major found live (at least
    // kMajorBytesFloor), checked whenever a collection is due anyway and at collectIfDue. So the payload in use peaks near twice the live payload plus those floors (what was
    // live at the last major may have died since, and as much again may have grown), and a major's O(live) cost
    // stays amortized over at least as many bytes allocated.
    Handle alloc(std::unique_ptr<Object> obj) {
        const std::size_t payload = obj->nativeBytes();
        return allocOwning(std::move(obj), payload);
    }

    // A safe point for code that grew values in place without allocating (List.extend with values that already
    // exist, BytesIO.write): runs the collection the payload pressure asks for, as the next allocation would,
    // so a loop that only grows and drops such values still has its garbage collected. Every handle the caller
    // still needs must be rooted, as around any allocation.
    void collectIfDue() {
        if (gcEnabled_) runDueCollection(0);
    }

    // Interned singletons.
    Handle none() const { return none_; }
    Handle ellipsis() const { return ellipsis_; }    // the `...` singleton (basic-indexing placeholder)
    Handle undefined() const { return undefined_; }  // sentinel for an unwritten slot-addressed local
    Handle makeBool(bool v) const { return v ? true_ : false_; }

    // Value-construction helpers — also the embedding surface for C++ callers.
    Handle makeInt(int64_t v) {
        if (v >= kSmallIntLo && v <= kSmallIntHi) return smallInts_[static_cast<std::size_t>(v - kSmallIntLo)];  // interned
        return allocOwning(std::make_unique<IntVal>(v), 0);
    }
    Handle makeFloat(double v) { return allocOwning(std::make_unique<FloatVal>(v), 0); }
    // Bytes that are not well-formed UTF-8 throw: a String holds UTF-8 only.
    Handle makeString(std::string v) { return alloc(std::make_unique<StrVal>(std::move(v))); }

    Handle global() const { return global_; }
    // Compile-time global resolution: builtinSlot(name) returns a fixed index into the global scope so
    // the compiler can emit a direct LoadGlobal, or -1 only if the name is not a global at all. A
    // standard builtin hits the frozen index table; an embedder-added global (registered after the
    // freeze) is found by its position in the global scope — stable because the scope only ever grows
    // by append — so it too resolves to LoadGlobal, never a name walk. globalSlot reads it positionally.
    int builtinSlot(const std::string& name) const {
        auto it = builtinIndex_.find(name);
        if (it != builtinIndex_.end()) return static_cast<int>(it->second);
        const auto& g = static_cast<const EnvValue&>(arena_.deref(global_));
        for (std::size_t i = 0; i < g.size(); ++i)
            if (g.nameAt(i) == name) return static_cast<int>(i);
        return -1;
    }
    Handle globalSlot(uint32_t i) const {
        return static_cast<const EnvValue&>(arena_.deref(global_)).at(i);
    }
    // A fresh scope whose parent is the given one (defaults to a module scope under global).
    Handle newScope(Handle parent) {
        requireScope(parent, "newScope");
        return alloc(std::make_unique<EnvValue>(parent));
    }
    // A module/file scope under global, with the per-file `arglist` and `argmain` bound into it.
    // `isMain` is true for a directly-run file (or the REPL), false for an imported module — so a
    // file can do `if argmain:` to run code only when executed directly. Defined in runtime.hpp
    // (it needs ListVal). The command-line arguments are set once by the embedder via setArgs().
    Handle newModuleScope(bool isMain = true);
    void setArgs(const std::vector<std::string>& args);

    // --- garbage collection ---
    // Temporary roots: handles held in C++ locals across an allocation must be protected here
    // (see RootScope below) so a mid-expression collection cannot reclaim them.
    void pushTemp(Handle h) { tempRoots_.push_back(h); }
    std::size_t tempMark() const { return tempRoots_.size(); }
    void popTempTo(std::size_t mark) {
        tempRoots_.resize(mark);
        if (tenuredTemps_ > mark) tenuredTemps_ = mark;
    }

    // Pinned roots: an out-of-order companion to tempRoots_. `pinHandle(h)` refcount-increments,
    // `unpinHandle(h)` decrements (removing at zero), and the GC treats every pinned handle as
    // reachable. Used by value.hpp's typed wrappers to keep freshly-allocated containers alive across
    // subsequent allocations without pinning to LIFO order — a wrapper's h_ can outlive whichever
    // frame allocated it (returned, stored in a Dict field, etc.).
    void pinHandle(Handle h) { ++pinnedRoots_[h]; }
    void unpinHandle(Handle h) {
        auto it = pinnedRoots_.find(h);
        if (it == pinnedRoots_.end()) return;   // no-op if not pinned (defensive)
        if (--it->second <= 0) pinnedRoots_.erase(it);
    }

    // Auxiliary root regions: the bytecode engine's operand stack lives in a C++ vector held by the
    // running BytecodeVM, not in tempRoots_. Registering that vector here (RAII, in execution order)
    // makes every operand it holds a GC root for as long as the frame is live. Nested frames each
    // register their own. Pointers stay valid because each frame owns its vector for its lifetime.
    void pushAuxRoots(const std::vector<Handle>* v) { auxRoots_.push_back(v); }
    // A pop with nothing to pop, or to a mark above the stack, is a misuse that would be undefined behaviour (or
    // register null regions the collector then reads): it throws. The RAII users pop in destructors, where it
    // holds by construction.
    void popAuxRoots() {
        if (auxRoots_.empty()) throw KiritoError("popAuxRoots: no auxiliary root region is registered");
        auxRoots_.pop_back();
    }
    // For a scope that registers a variable number of regions: take a mark, later drop back to it.
    std::size_t auxRootMark() const noexcept { return auxRoots_.size(); }
    void popAuxRootsTo(std::size_t mark) {
        if (mark > auxRoots_.size())
            throw KiritoError("popAuxRootsTo: mark " + std::to_string(mark) + " is above the " +
                              std::to_string(auxRoots_.size()) + " registered auxiliary root regions");
        auxRoots_.resize(mark);
    }

    // Nesting depth of native iterator pulls, bounding a cyclic `_iter_` (see SourceCursor::next).
    int& iteratorDepth() noexcept { return iteratorDepth_; }

    // Operand-stack buffer pool. Every Kirito call constructs a BytecodeVM whose operand stack is a
    // std::vector<Handle>; allocating a fresh buffer (reserve(16)) per call is a glibc malloc/free on
    // the hot path (audit S3). Instead a frame BORROWS a cleared, capacity-retaining buffer from this
    // per-VM free-list and returns it on destruction, so a warm buffer's storage is reused across
    // calls (recursion / map callbacks) with no allocation after warm-up. An idle pooled buffer is
    // empty and is NOT an aux root (only a live frame registers its &stack_ via pushAuxRoots), so it
    // holds no reachable handles and never affects GC. Pool size is bounded by peak call depth.
    std::vector<Handle> acquireStack() {
        if (stackPool_.empty()) { std::vector<Handle> s; s.reserve(16); return s; }
        std::vector<Handle> s = std::move(stackPool_.back());
        stackPool_.pop_back();
        s.clear();   // capacity retained; contents dropped (no stale handles)
        return s;
    }
    void releaseStack(std::vector<Handle>&& s) {
        s.clear();
        stackPool_.push_back(std::move(s));
    }

    // --- bytecode engine (the sole execution engine, behind the AST boundary) ---
    // A compiled Proto's literal constants are pinned here so they live for the VM's lifetime (the
    // Proto is cached as long as its AST is retained), giving O(1) LoadConst with no re-allocation.
    void pinConst(Handle h) { bytecodeConsts_.push_back(h); }
    // Per-body Proto cache, keyed by the body's stable address: each body is compiled lazily on first
    // execution and the Proto reused thereafter. The compiler handles every body (a genuine program
    // error propagates as a KiritoError instead), so a cached entry is always a real Proto.
    bool protoTried(const void* key) const { return protoCache_.find(key) != protoCache_.end(); }
    const Proto* protoGet(const void* key) const {
        auto it = protoCache_.find(key);
        return it != protoCache_.end() ? it->second.get() : nullptr;
    }
    void protoPut(const void* key, std::unique_ptr<Proto> p) { protoCache_[key] = std::move(p); }

    // Every GC root, in one place, so the minor and major collectors agree on reachability: interned
    // singletons, globals, the module/path caches, the REPL scope, `arglist`, the class registry, temp
    // roots, C++-side pinned wrappers, the pinned bytecode literal pool, and every live operand stack.
    // `firstTemp`: where to start in the temp roots (a minor leaves out those it need not look at).
    template <class F>
    void forEachRoot(F&& f, std::size_t firstTemp = 0) const {
        f(none_); f(ellipsis_); f(true_); f(false_); f(undefined_); f(global_);
        for (Handle h : smallInts_) f(h);
        if (replScopeReady_) f(replScope_);
        for (const auto& [name, h] : moduleCache_) f(h);
        for (const auto& [p, h] : pathCache_) f(h);
        if (arglist_.slot) f(arglist_);  // the per-file `arglist`, shared by every module scope
        for (const auto& [name, h] : classRegistry_) f(h);  // keep deserializable classes alive
        for (std::size_t i = firstTemp; i < tempRoots_.size(); ++i) f(tempRoots_[i]);
        for (const auto& [h, cnt] : pinnedRoots_) { (void)cnt; f(h); }  // C++-side pinned wrappers
        for (Handle h : bytecodeConsts_) f(h);              // pinned bytecode literal pool
        for (const std::vector<Handle>* region : auxRoots_)  // live bytecode operand stacks
            for (Handle h : *region) f(h);
    }

    // MAJOR collection: the full scan-everything mark-sweep. Reclaims young AND old dead objects,
    // including old-spanning dead cycles that a minor leaves floating. Explicit collectGarbage() is a
    // major, and the automatic cadence promotes every kMajorEveryMinors-th collection to one.
    void collectGarbage() {
        GcTimer timer(majorNanos_);
        arena_.clearMarks();
        std::vector<Handle>& work = gcWork_; work.clear();
        auto enqueue = [&](Handle h) { if (arena_.markIfUnmarked(h)) work.push_back(h); };
        forEachRoot(enqueue);
        std::vector<Handle>& childbuf = gcChildbuf_;
        while (!work.empty()) {
            Handle h = work.back();
            work.pop_back();
            childbuf.clear();
            arena_.deref(h).children(childbuf);
            for (Handle c : childbuf) enqueue(c);
        }
        const ObjectArena::Survivors live = arena_.sweep();   // counted in the sweep: no 2nd O(capacity) walk (L2)
        ++majorCount_;
        tenuredTemps_ = tempRoots_.size();
        allocsSinceMajor_ = 0;
        allocsSinceGc_ = 0;
        majorBytesBudget_ = std::max(kMajorBytesFloor, live.nativeBytes);
        // Adaptive retarget: the next MAJOR after ~4× the live set (floored). Proportional to live is
        // what amortizes a major's O(live) cost to O(1) per allocation, so this is deliberately NOT
        // capped: a hard ceiling would make a genuinely large heap pay a full mark+sweep every fixed
        // number of allocations, which is the one way to turn this quadratic. The nursery bounds the
        // PAUSE (see kMinorNursery); this bounds the total WORK. Pinned off by setGcThreshold().
        // Measured after the sweep, so `live` is the true surviving set, not floating garbage.
        if (gcAdaptive_)
            gcThreshold_ = std::max(kGcThresholdFloor, live.objects * 4);
    }

    // MINOR collection: scans only the young generation. Marks young objects reachable from the roots
    // and from the remembered set (old objects the write barrier flagged as pointing into the nursery),
    // stopping the trace at old-object boundaries; then frees dead young objects and promotes the
    // survivors in place. O(young + remembered), not O(heap) — the churn-reclaiming fast path.
    void minorCollect() {
        GcTimer timer(minorNanos_);
        arena_.clearYoungMarks();
        std::vector<Handle>& work = gcWork_; work.clear();
        auto enqueue = [&](Handle h) { if (arena_.markIfYoungUnmarked(h)) work.push_back(h); };
        forEachRoot(enqueue, tenuredTemps_);
        std::vector<Handle>& childbuf = gcChildbuf_;
        // Seed from the remembered set: an old object's young children are roots for this minor. A
        // card-tracked container (List/Dict/Set) enumerates only its DIRTY cards — the recently-written
        // regions — so a growing container's rescan is O(new), not O(all children). Full-rescan types
        // (Env/Instance/Module/Class) inherit childrenInDirtyCards = children().
        for (Object* c : arena_.remembered()) {
            childbuf.clear();
            c->childrenInDirtyCards(childbuf);
            for (Handle ch : childbuf) enqueue(ch);
        }
        // An OLD operand-stack object that holds young handles in NON-barriered storage (a lazy
        // IterCursor's buffered source elements) is not in the remembered set and is skipped by the
        // young-only root scan above — a minor would sweep its buffer. Such an object promotes to old
        // MID-LOOP (its allocating body outlives a minor), so re-trace its children here every minor.
        // Bounded to the few objects that flag gcNeedsRootRescan() (only IterCursor), so this is not the
        // full-old-root rescan the generational design avoids.
        for (const std::vector<Handle>* region : auxRoots_)
            for (Handle h : *region) {
                if (h.generation == 0) continue;
                Object& o = arena_.deref(h);
                if (!o.gcYoung() && o.gcNeedsRootRescan()) {
                    childbuf.clear();
                    o.children(childbuf);
                    for (Handle ch : childbuf) enqueue(ch);
                }
            }
        while (!work.empty()) {
            Handle h = work.back();
            work.pop_back();
            childbuf.clear();
            arena_.deref(h).children(childbuf);
            for (Handle c : childbuf) enqueue(c);
        }
        arena_.sweepYoung();
        arena_.resetRemembered();
        ++minorCount_;
        tenuredTemps_ = tempRoots_.size();
        allocsSinceGc_ = 0;   // NOT allocsSinceMajor_: a major is spaced by allocation, not by minors
    }

    // Pin an explicit collection threshold; disables the adaptive retarget so the value sticks
    // exactly (tests use setGcThreshold(1) to collect on every allocation).
    void setGcThreshold(std::size_t n) {
        requireGcThreshold(n);
        // Pins BOTH cadences, preserving this call's original meaning: a collection every n
        // allocations, every kMajorEveryMinors-th of them a major. setGcThreshold(1) therefore still
        // collects on every allocation (the write-barrier soak depends on it).
        minorThreshold_ = n;
        gcThreshold_ = n * kMajorEveryMinors;
        gcAdaptive_ = false;
    }
    // The largest threshold whose major interval (n * kMajorEveryMinors) still fits a size_t.
    static constexpr std::size_t maxGcThreshold() { return SIZE_MAX / kMajorEveryMinors; }
    // 0 does not mean "never" or "the default" here (the dispatcher's 0 does), and a value above
    // maxGcThreshold() would wrap the major interval to a small number: both are caller mistakes. Static, so the
    // dispatcher validates a threshold before any worker VM reads it.
    static void requireGcThreshold(std::size_t n) {
        if (n == 0 || n > maxGcThreshold())
            throw KiritoError("setGcThreshold: the threshold must be from 1 to " + std::to_string(maxGcThreshold()) +
                              ", got " + std::to_string(n));
    }
    void setGcEnabled(bool on) { gcEnabled_ = on; }
    bool gcEnabled() const { return gcEnabled_; }   // current setting (for a scoped GcPauseScope)
    // Function inlining is a compile-time optimization (semantics-preserving); this flag disables the
    // code-generation TRANSFORM for debugging (`ki --no-inline` / KIRITO_NO_INLINE). Validation that is
    // part of the language (e.g. the write-through-closure ban) always runs regardless of this flag, so
    // inlined and non-inlined builds accept exactly the same programs and produce identical results.
    void setInliningEnabled(bool on) { inliningEnabled_ = on; }
    bool inliningEnabled() const { return inliningEnabled_; }
    std::size_t liveCount() const { return arena_.liveCount(); }

    // --- GC statistics (the `--gc-stats` yardstick) — counting is free; timing reads a steady clock
    // twice per collection, immaterial since collections are infrequent. `youngCount` is the current
    // nursery occupancy; `arenaCapacity` the slot high-water mark. ---
    std::size_t gcMinorCount() const { return minorCount_; }
    std::size_t gcMajorCount() const { return majorCount_; }
    uint64_t gcMinorNanos() const { return minorNanos_; }
    uint64_t gcMajorNanos() const { return majorNanos_; }
    std::size_t youngCount() const { return arena_.youngCount(); }
    std::size_t arenaCapacity() const { return arena_.capacity(); }

    // Call-depth guard: the VM still recurses on the native C++ stack (one nested call/compile
    // descends into BytecodeVM::run again), so unbounded Kirito recursion would overflow it and crash
    // the host. A RAII CallGuard throws a catchable error instead. TWO limits, whichever trips first:
    //   1. a fixed call COUNT (maxCallDepth_) — the cheap common-case bound for shallow Kirito frames;
    //   2. actual native STACK USAGE (maxStackBytes_) — because a call routed through a native
    //      higher-order builtin (`sorted(key=g)`, `xs.sort(key=g)`, `apply(g)`, `min/max(key=g)`)
    //      carries a much deeper C++ frame, so a *count* calibrated for a bare Kirito call overflows
    //      the stack long before it fires (A04-1: a hard SIGSEGV). We estimate usage from the address
    //      of a stack local relative to a base captured at the outermost call of this run.
    void enterCall() {
        if (callDepth_ == 0) stackBase_ = stackPosition();   // top of this run's native stack
        else requireStack(maxStackBytes_);
        if (++callDepth_ > maxCallDepth_) {
            --callDepth_;
            throw KiritoError("maximum recursion depth exceeded");
        }
    }
    void leaveCall() { --callDepth_; }
    // Parsing and compiling a source text recurses as deep as the text is nested, without passing a call
    // guard on the way: so it may only start while half of the stack budget is still free.
    void requireStackForSource() const {
        if (callDepth_ > 0) requireStack(maxStackBytes_ / 2);
    }
    std::size_t callDepth() const { return callDepth_; }  // for strict StopIteration attribution
    // 0 would refuse every call (each one is "past" the limit): a caller mistake, rejected like setGcThreshold(0).
    void setMaxCallDepth(std::size_t n) {
        requirePositiveLimit("setMaxCallDepth", n);
        maxCallDepth_ = n;
    }
    void setMaxStackBytes(std::size_t n) {
        requirePositiveLimit("setMaxStackBytes", n);
        maxStackBytes_ = n;
    }
#if defined(KIRITO_SANITIZER_BUILD)
    static constexpr std::size_t kDefaultMaxCallDepth = 350;   // see maxCallDepth_ for why a sanitizer build is lower
#else
    static constexpr std::size_t kDefaultMaxCallDepth = 1000;
#endif

    // Expose a C++ callable (or any value) as a Kirito global — the simplest extension point.
    void registerGlobal(const std::string& name, Handle value) {
        static_cast<EnvValue&>(arena_.deref(global_)).define(arena_, name, arena_.requireLive(value, "registerGlobal"));
    }

    // --- extension / module API (defined in runtime.hpp) ---
    using ModuleFactory = std::function<Handle(KiritoVM&)>;
    void registerModule(std::string name, ModuleFactory factory);
    template <class T> void install();              // install a NativeModule subclass (one-liner)
    // Register a module whose body is Kirito source compiled into the binary (a "frozen" module):
    // its top-level bindings become the module's members, evaluated once per VM on first import.
    void registerSourceModule(std::string name, std::string_view source);
    Handle importModule(const std::string& name);   // native module, then <name>.ki on the lib path

    // Directories searched (in order) when importing a `.ki` module file.
    void addLibPath(std::string dir) { libPaths_.push_back(std::move(dir)); }
    const std::vector<std::string>& libPaths() const { return libPaths_; }

    // The chunk (file / frozen-module name) currently being evaluated. Functions stamp this at
    // definition time so an error escaping a later call is attributed to its defining file, not to
    // whichever script invoked it. RAII scope keeps the stack balanced across nested imports.
    class ChunkFileScope {
    public:
        // `mod` is the name of the module whose body is executing — used to qualify a class defined
        // here as `module:Class` (empty for the main script, the REPL, and the frozen stdlib, whose
        // classes keep bare names). Pushed in lockstep with the chunk file so the two never diverge.
        // Takes INTERNED chunk-name indices (see internChunkName), so entering a frame pushes two
        // uint32_t rather than copying two std::string per call (A2). Interning is idempotent and the
        // table is VM-lifetime, so the hot caller (callFull) caches its indices on the KiFunction and
        // this becomes zero per-call allocation.
        ChunkFileScope(KiritoVM& vm, uint32_t fileIdx, uint32_t modIdx = 0)
            : vm_(vm) { vm_.chunkFiles_.push_back(fileIdx); vm_.moduleNames_.push_back(modIdx); }
        ~ChunkFileScope() { vm_.chunkFiles_.pop_back(); vm_.moduleNames_.pop_back(); }
        ChunkFileScope(const ChunkFileScope&) = delete;
        ChunkFileScope& operator=(const ChunkFileScope&) = delete;
    private:
        KiritoVM& vm_;
    };
    // Intern a chunk/module name into the VM-lifetime table; "" is always index 0. Idempotent (deduped),
    // O(1) amortized. The returned index is stable for the VM's life.
    uint32_t internChunkName(std::string_view s) {
        if (s.empty()) return 0;
        std::string key(s);
        auto it = chunkNameIntern_.find(key);
        if (it != chunkNameIntern_.end()) return it->second;
        uint32_t idx = static_cast<uint32_t>(chunkNameTable_.size());
        chunkNameTable_.push_back(key);
        chunkNameIntern_.emplace(std::move(key), idx);
        return idx;
    }
    // A returned reference is only ever consumed transiently (copied into an error/traceframe/KiFunction);
    // it must not be held across a later internChunkName (which may reallocate the table). Single-threaded
    // per VM and interning happens only at frame entry / module load, so no live reference spans an intern.
    const std::string& chunkNameAt(uint32_t idx) const { return chunkNameTable_[idx]; }
    const std::string& currentChunkFile() const {
        return chunkNameAt(chunkFiles_.empty() ? 0 : chunkFiles_.back());
    }
    // The module whose body is currently executing, or "" for the main script / REPL / frozen stdlib /
    // native code. A user `.ki` module reached via import(name) sets this to its clean import name, so a
    // class it defines is qualified `name:Class` (making same-named classes in different modules
    // distinct to isinstance / typed catch / serialization). See classBareName / typeMatches.
    const std::string& currentModuleName() const {
        return chunkNameAt(moduleNames_.empty() ? 0 : moduleNames_.back());
    }

    // VM-local traceback of the most recent error (the call chain it unwound through, innermost-first).
    // Filled by the bytecode VM as an exception escapes its frames; read by `sys.traceback()` inside a
    // `catch`, and by the CLI to print a traceback for an uncaught error.
    void setLastTraceback(std::vector<TraceFrame> tb) { lastTraceback_ = std::move(tb); }
    const std::vector<TraceFrame>& lastTraceback() const { return lastTraceback_; }

    // Class + deserializer registries (used by serialize/dump to reconstruct objects by class name).
    void registerClass(const std::string& name, Handle cls) { classRegistry_[name] = arena_.requireLive(cls, "registerClass"); }
    // The class registered under `name`, or nullptr if none.
    // The one built-in StopIteration class value (also bound as the global `StopIteration`). Cached so
    // the generator sentinel is matched by object IDENTITY, not by name — a same-named class from a
    // user module cannot masquerade as it. Kept alive by the global binding, so this is non-owning.
    Handle stopIterationClass() const { return stopIterationClass_; }
    const Handle* findClass(const std::string& name) const {
        auto it = classRegistry_.find(name);
        return it != classRegistry_.end() ? &it->second : nullptr;
    }
    // Look up a class for (de)serialization by its stored identity name. Tries the exact (possibly
    // qualified `module:Class`) name first; if absent, falls back to any registered class sharing the
    // bare class-part — so a blob written by one module still reconstructs against a same-named class
    // present under a different module, and an OLD bare-name blob resolves to a now-qualified class.
    // Returns null only when no class shares the bare name (caller then rebuilds or errors clearly).
    const Handle* findClassFuzzy(const std::string& name) const {
        if (const Handle* h = findClass(name)) return h;
        std::string_view bare = classBareName(name);
        for (const auto& [k, h] : classRegistry_)
            if (classBareName(k) == bare) return &h;
        return nullptr;
    }
    // A native type opts into deserialization by registering reconstructor(vm, state) -> object.
    void registerDeserializer(std::string name, std::function<Handle(KiritoVM&, Handle)> fn) {
        deserializers_[std::move(name)] = std::move(fn);
    }
    const std::function<Handle(KiritoVM&, Handle)>* findDeserializer(const std::string& name) const {
        auto it = deserializers_.find(name);
        return it != deserializers_.end() ? &it->second : nullptr;
    }

    std::string stringify(Handle h) const;   // String(h); `h` need not be rooted (runtime.hpp)

    // --- multiprocessing hookup (dispatcher.hpp) ---
    // The dispatcher coordinating worker VMs. Null for a bare/embedded VM (then the `parallel` module
    // is absent); the `ki` interpreter builds every VM through a KiritoDispatcher.
    void setDispatcher(KiritoDispatcher* d) { dispatcher_ = d; }
    KiritoDispatcher* dispatcher() const { return dispatcher_; }
    // True while a worker VM is re-evaluating a spawned function's source-file top level to rebuild its
    // closure (the "bootstrap" phase). `parallel.spawn` refuses to run in this window: a top-level
    // spawn re-executed by every worker load is an unbounded fork bomb (guard such calls with
    // `if argmain:`). The main entry run does NOT set this — its first spawn is the legitimate kickoff.
    void setBootstrapping(bool b) { bootstrapping_ = b; }
    bool bootstrapping() const { return bootstrapping_; }
    // The retained AST of a chunk by its file/chunk name (set when evaluated). Used by the dispatcher
    // to reconstruct a spawned function by its source span in a worker VM. Null if not loaded here.
    const ast::Program* programForFile(const std::string& f) const {
        auto it = programByFile_.find(f);
        return it != programByFile_.end() ? it->second : nullptr;
    }

    // Lex, parse, and evaluate a chunk of Kirito source in a fresh module scope; returns the
    // handle of the last expression's value (or None). Defined in runtime.hpp.
    Handle runSource(std::string_view source, std::string_view chunkName = "<main>");

    // Like runSource but reuses one persistent module scope across calls, so bindings survive
    // between lines — for the REPL. Defined in runtime.hpp.
    Handle runRepl(std::string_view source);

    // Keep a parsed chunk alive for the VM's lifetime so function bodies (referenced by closures
    // that may outlive the call) never dangle. Defined in runtime.hpp (needs a complete Program).
    void retainChunk(std::unique_ptr<ast::Program> chunk);

    // Snapshot the global scope's bindings into a name->index table, once, after all builtins are
    // installed. Every builtin keeps its position (the global scope only ever grows by append), so a
    // compile-time LoadGlobal(index) reads it in O(1) with no name walk.
    void buildBuiltinIndex() {
        const auto& g = static_cast<const EnvValue&>(arena_.deref(global_));
        uint32_t i = 0;
        for (const auto& [name, h] : g.locals()) { (void)h; builtinIndex_.emplace(name, i++); }
    }

    // Shared lex->parse->retain->evaluate against a given scope. Defined in runtime.hpp.
    // `indexTopLevel` gives the scope's top-level bindings fixed slots + LoadVar addressing (a real
    // module/script scope); it is left false for the REPL's persistent dynamic scope and bare evals.
    // `moduleName` qualifies the classes defined here, as for an imported module.
    Handle evalIn(std::string_view source, Handle scope, std::string_view chunkName = {},
                  bool indexTopLevel = false, std::string_view moduleName = {});

    ~KiritoVM();  // out-of-line so unique_ptr<ast::Program> sees a complete type

    // The active VM on the current thread — used by the InstanceValue hash/equals slot so a
    // `_hash_` or `_eq_` method defined on a user class can be invoked from const, no-arena
    // protocol methods that Dict/Set call into. `nullptr` outside any live VM.
    static KiritoVM* activeVM() { return activeHead_; }

private:
    // Registers the built-in globals (len, ...): the constructor's job alone. While it was public, a second call
    // re-defined every builtin over an embedder's registerGlobal replacement and swapped the StopIteration class.
    // Defined in runtime.hpp.
    void installBuiltins();
    static void requirePositiveLimit(const char* who, std::size_t n) {
        if (n == 0) throw KiritoError(std::string(who) + ": the limit must be at least 1, got 0");
    }
    // Registers the bundled stdlib modules: the constructor's job alone. While it was public, a second call
    // re-registered every standard module and so silently replaced an embedder's registerModule override of one
    // (a disabled `sys` came back).
    void installStandardLibrary();
    // Every reader of a scope casts it to EnvValue, so a handle of another kind is rejected where an embedder
    // hands one in (newScope, evalIn) instead of being read as the wrong type.
    void requireScope(Handle h, const char* who) const {
        const Object& o = arena_.deref(h);
        if (o.kind() != ValueKind::Environment)
            throw KiritoError(std::string(who) + ": expected a scope (global(), newScope or newModuleScope), got '" +
                              o.typeName() + "'");
    }
    [[no_unique_address]] pool::ThreadCacheLease poolLease_;   // first, so it outlives every object below

    // The live VMs of this thread, most recent first, linked through the VMs themselves: destruction in
    // any order unlinks exactly one, so activeVM() is always a live VM or null (A06-1). A raw pointer, not
    // a container, because thread_local destructors are unreliable on MinGW (see pool.hpp).
    static inline thread_local KiritoVM* activeHead_ = nullptr;
    KiritoVM* olderActive_ = nullptr;

    ObjectArena arena_;
    Handle none_;
    Handle ellipsis_;
    Handle true_;
    Handle false_;
    Handle undefined_;
    Handle global_;
    fum::unordered_map<std::string, uint32_t> builtinIndex_;  // builtin name -> global slot (LoadGlobal)
    std::vector<std::unique_ptr<ast::Program>> chunks_;
    std::vector<std::unique_ptr<NativeModule>> nativeModules_;
    fum::unordered_map<std::string, ModuleFactory> moduleFactories_;
    fum::unordered_map<std::string, Handle> moduleCache_;   // keyed by module name
    fum::unordered_map<std::string, Handle> pathCache_;     // keyed by resolved absolute path
    // chunk file/name -> its retained Program (the AST lives in chunks_; this just indexes it by file
    // so the dispatcher can find a spawned function's definition by source span in a worker VM).
    fum::unordered_map<std::string, const ast::Program*> programByFile_;
    KiritoDispatcher* dispatcher_ = nullptr;
    bool bootstrapping_ = false;  // worker re-evaluating a spawned fn's module top level (A19-1 guard)
    // Circular-import guard: names/paths currently mid-load, and the active chain (for diagnostics).
    // A module is published to moduleCache_ only after its body finishes, so a re-entrant import of
    // an in-progress module is a cycle — detected here instead of recursing until the stack blows.
    fum::unordered_set<std::string> importing_;
    std::vector<std::string> importStack_;
    std::vector<std::string> libPaths_;
    std::vector<uint32_t> chunkFiles_;   // interned indices; see ChunkFileScope / internChunkName
    std::vector<uint32_t> moduleNames_;  // interned indices; module owning the executing chunk
    std::vector<std::string> chunkNameTable_{std::string()};  // index 0 == "" (the empty/main sentinel)
    std::unordered_map<std::string, uint32_t> chunkNameIntern_;  // dedupe -> index
    std::vector<TraceFrame> lastTraceback_;  // call chain of the most recent error (see setLastTraceback)
    Handle replScope_{};
    bool replScopeReady_ = false;
    Handle arglist_{};  // the command-line arguments as a List, bound as `arglist` in every module scope
    std::vector<Handle> tempRoots_;
    // The first `tenuredTemps_` temp roots have been through a collection, so what they name is old and a
    // minor can skip them. Without this, building a result of n rooted elements costs O(n^2 / nursery).
    std::size_t tenuredTemps_ = 0;
    // Reused GC mark-stack + child scratch: hoisted out of collectGarbage/minorCollect so a collection
    // no longer malloc/frees (and page-faults) a ~256 KB buffer every time — a measured per-minor jitter
    // source. clear() keeps capacity. Safe to share between minor and major: the VM is single-threaded
    // and a minor never nests inside a major (children() cannot allocate, so no collection re-enters).
    std::vector<Handle> gcWork_;
    std::vector<Handle> gcChildbuf_;
    // Pinned C++-side roots — see pinHandle/unpinHandle. Refcount-map keyed by handle so the same h
    // can be pinned by multiple wrappers (shared_ptr<Pin> copies).
    fum::unordered_map<Handle, int> pinnedRoots_;
    // Class + deserializer registries for object-graph deserialization (serialize/dump): a class is
    // registered by name when defined, so a serialized instance can be reconstructed by looking its
    // class up here; a native type can register a reconstructor(state)->object to participate.
    fum::unordered_map<std::string, Handle> classRegistry_;
    Handle stopIterationClass_{};  // the built-in StopIteration class (see stopIterationClass())
    fum::unordered_map<std::string, std::function<Handle(KiritoVM&, Handle)>> deserializers_;
    std::vector<Handle> smallInts_;
    static constexpr int64_t kSmallIntLo = -256;
    static constexpr int64_t kSmallIntHi = 256;
    // --- bytecode engine state ---
    friend struct RootScope;
    template <std::size_t N> friend class AuxRoots;
    const RootScope* innermostRootScope_ = nullptr;     // misuse check only: see RootScope
    std::vector<const std::vector<Handle>*> auxRoots_;   // live operand stacks (GC roots)
    std::vector<std::vector<Handle>> stackPool_;         // reusable operand-stack buffers (acquireStack)
    std::vector<Handle> bytecodeConsts_;                 // pinned literal pool of every compiled Proto
    fum::unordered_map<const void*, std::unique_ptr<Proto>> protoCache_;  // per-body compiled cache
    // RAII: accumulate one collection's wall time into a counter. Two steady-clock reads per GC — GCs
    // are infrequent, so this never shows up in throughput; it's the yardstick for the churn work.
    struct GcTimer {
        uint64_t& sink;
        std::chrono::steady_clock::time_point t0;
        explicit GcTimer(uint64_t& s) : sink(s), t0(std::chrono::steady_clock::now()) {}
        ~GcTimer() {
            sink += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0).count());
        }
        GcTimer(const GcTimer&) = delete;
        GcTimer& operator=(const GcTimer&) = delete;
    };
    std::size_t allocsSinceGc_ = 0;      // since the last collection of either kind (minor trigger)
    std::size_t gcThreshold_ = 100000;   // allocations between MAJOR collections (adaptive; see below)
    // The nursery: allocations between MINOR collections. Fixed and small, because a minor costs
    // O(young) — bounding the nursery bounds the pause, so the pause stream is many uniform blips
    // instead of a few lumps, and the arena's high-water is bounded near live + this.
    //
    // 32768 is the measured knee, not a guess (tools/tests/bench, intra-run per-rep CV — the jitter a
    // user actually feels, as opposed to whole-run wall time, which averages it away). Sweeping
    // 16384/32768/65536/131072: smaller keeps steadying dict_ops but costs sum_loop 22% throughput,
    // because a minor rescans every remembered old container IN FULL, and a growing List re-remembers
    // itself on every append — so halving the nursery doubles the rescan of the same list. (Card
    // marking is the real answer to that and is a much larger change.) Larger walks back toward the
    // old bimodal pauses. At 32768, against 1.15.0: no workload regressed, sort and string_ops each
    // ~25% faster, per-rep CV 0.265->0.055 (sum_loop) / 0.509->0.374 (dict_ops) / 0.589->0.410
    // (string_ops), arena high-water 1.6-6.5x smaller.
    // setGcThreshold() pins BOTH cadences, so setGcThreshold(1) still collects on every allocation.
    static constexpr std::size_t kMinorNursery = 32768;
    std::size_t minorThreshold_ = kMinorNursery;
    // How many minors' worth of allocation a major is spaced by when a threshold is PINNED (the
    // adaptive path uses the live set instead). Keeps setGcThreshold(n)'s old meaning: a collection
    // every n allocations, every 8th of them a major.
    static constexpr std::size_t kMajorEveryMinors = 8;
    std::size_t allocsSinceMajor_ = 0;
    // alloc for an object whose nativeBytes() is known to be `payload`: an Integer or a Float owns nothing, and
    // the hottest allocations skip the virtual call.
    Handle allocOwning(std::unique_ptr<Object> obj, std::size_t payload) {
        if (gcEnabled_) {
            ++allocsSinceMajor_;
            // Inline, the common case costs one test; a payload adds one more. Old growth is weighed by
            // runDueCollection, at every collection this triggers and at the safe points (collectIfDue), so a due
            // major waits at most one nursery.
            if (++allocsSinceGc_ >= minorThreshold_ || (payload != 0 && arena_.youngBytes() + payload >= kNurseryBytes))
                runDueCollection(payload);
            if (payload != 0) arena_.noteAllocatedPayload(payload);   // after the collection: `obj` is not in the arena yet
        }
        return arena_.alloc(std::move(obj));
    }
    // The collection alloc/collectIfDue owe, if any, before `incoming` payload bytes are allocated.
    void runDueCollection(std::size_t incoming) {
        const bool majorPayloadDue = arena_.oldGrowthBytes() >= majorBytesBudget_;
        if (allocsSinceGc_ >= minorThreshold_ || arena_.youngBytes() + incoming >= kNurseryBytes) {
            // Two independent cadences. A minor costs O(young), so it runs on a small FIXED
            // nursery — often, but each one cheap and the same size every time. A major costs
            // O(live), so it runs on a live-proportional cadence, which is what keeps its cost
            // amortized to O(1) per allocation. Sharing one threshold (as this did) forced a
            // choice between frequent expensive majors and a nursery so large that a "minor"
            // cost nearly as much as a major — bimodal pauses, and the whole point of the
            // generational split thrown away.
            if (allocsSinceMajor_ >= gcThreshold_ || majorPayloadDue) collectGarbage();
            else minorCollect();
        } else if (majorPayloadDue) {
            collectGarbage();   // old payload grew past the budget (a minor promoted it, or old values grew)
        }
    }

    // The old-generation payload growth (ObjectArena::oldGrowthBytes) a major is due at: the live payload the
    // last major found, at least kMajorBytesFloor. See alloc.
    static constexpr std::size_t kNurseryBytes = std::size_t{32} << 20;
    static constexpr std::size_t kMajorBytesFloor = std::size_t{64} << 20;
    std::size_t majorBytesBudget_ = kMajorBytesFloor;
    std::size_t minorCount_ = 0;
    std::size_t majorCount_ = 0;
    uint64_t minorNanos_ = 0;
    uint64_t majorNanos_ = 0;
    // When adaptive (the default — nobody pinned a threshold via setGcThreshold), each MAJOR retargets
    // the next one to a multiple of the set that survived it. Proportional to live is what amortizes a
    // major's O(live) cost to O(1) per allocation. An explicit setGcThreshold() pins it and turns this
    // off (tests rely on e.g. setGcThreshold(1) collecting on every allocation).
    bool gcAdaptive_ = true;
    // The floor only binds when the live set is small (< floor/4): allocation-heavy but low-live
    // workloads — tight loops and deep recursion (fib) — which churn transient boxes while keeping
    // almost nothing live. It must stay a comfortable multiple of kMinorNursery, or the major trigger
    // fires first every time and minors never run at all (measured: a floor at or below the nursery
    // turns dict_ops major-only and its CV back up to 0.785 — worse than before the generational GC).
    // 131072 = 4 nurseries. Larger-live workloads never reach it (the adaptive 4x live dominates).
    // Note majors are NOT rationed beyond this: the floating garbage a promote-on-first-survival
    // policy leaves behind means rarer majors grow the arena, and a big arena costs more to sweep
    // than it saves in skipped majors — spacing majors 8x further apart measured WORSE on every
    // workload (sum_loop 623M vs 483M, arena 18M vs 4M). setGcThreshold() still pins an exact value.
    static constexpr std::size_t kGcThresholdFloor = 131072;
    bool gcEnabled_ = true;
    bool inliningEnabled_ = true;   // ki --no-inline / KIRITO_NO_INLINE disables the inline transform
    std::size_t callDepth_ = 0;
    int iteratorDepth_ = 0;
    // Conservative default for an 8 MB stack with deep per-call expression nesting; embedders with
    // a smaller stack can lower it via setMaxCallDepth(). Sanitizer builds use far larger native
    // frames (redzones + shadow), so the same Kirito depth overflows the stack long before this
    // guard would fire — drop the default under ASan so the guard still throws cleanly.
    // Sanitizer value of kDefaultMaxCallDepth, measured: a bare recursion physically overflows a DEFAULT 8 MB
    // stack at ~490 ASan frames, so the old count of 500 sat right on the cliff — it raced the overflow and lost
    // (a hard stack-overflow abort) unless the harness first raised the stack (the post-work gate does
    // `ulimit -s 262144`).
    // 350 trips well below ~490 so the COUNT guard wins even at the default stack (a plain `ki-asan`
    // run, or a third-party tester's, gets a clean "maximum recursion depth exceeded" instead of a
    // SIGSEGV), while staying above the deepest LEGITIMATE recursion in the suite — the GC-unwind test
    // in test_exceptions_cpp descends 301 frames before the user throws, and must reach its own throw,
    // not this guard. The unbounded-recursion tests only assert that the guard fires at all.
    std::size_t maxCallDepth_ = kDefaultMaxCallDepth;
    // ~6 MB of an 8 MB stack: leaves headroom for the frames below the captured base + the throw path,
    // and trips a deep-native-frame recursion (A04-1) before it can overflow. The same under a sanitizer:
    // stackPosition() measures the real stack there too, and its larger frames hit maxCallDepth_ first.
    std::size_t maxStackBytes_ = 6u * 1024 * 1024;
    // Where the native stack currently ends, approximately.
    static std::uintptr_t stackPosition() {
#if defined(KIRITO_SANITIZER_BUILD) && defined(__GNUC__)
        return reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));   // ASan may keep locals on its heap
#else
        char probe;
        return reinterpret_cast<std::uintptr_t>(&probe);
#endif
    }
    void requireStack(std::size_t limit) const {
        const std::uintptr_t cur = stackPosition();
        // uintptr_t arithmetic (not pointer subtraction of unrelated objects) so it stays defined.
        const std::uintptr_t used = stackBase_ > cur ? stackBase_ - cur : cur - stackBase_;
        if (used > limit) throw KiritoError("maximum recursion depth exceeded");
    }
    std::uintptr_t stackBase_ = 0;   // native-stack top captured at the outermost (depth-0) call
};

// RAII call-depth guard: increments on entry, decrements on scope exit (even when unwinding).
struct CallGuard {
    KiritoVM& vm;
    explicit CallGuard(KiritoVM& v) : vm(v) { vm.enterCall(); }
    ~CallGuard() { vm.leaveCall(); }
    CallGuard(const CallGuard&) = delete;
    CallGuard& operator=(const CallGuard&) = delete;
};

// RAII protector: handles added here are GC roots until the scope ends. Use wherever the
// evaluator holds a handle in a C++ local while doing more work that may allocate.
//
// Only the INNERMOST open scope may be added to: all scopes share one stack, so a handle added to an outer
// scope goes when the inner one ends. A result that must outlive an inner scope belongs in an aux region
// (AuxRoots). Every build checks this (invariant(), common.hpp).
struct RootScope {
    KiritoVM& vm;
    std::size_t mark;
    explicit RootScope(KiritoVM& v)
        : vm(v), mark(v.tempMark()), enclosing_(std::exchange(v.innermostRootScope_, this)) {}
    ~RootScope() {
        vm.popTempTo(mark);
        vm.innermostRootScope_ = enclosing_;
    }
    RootScope(const RootScope&) = delete;
    RootScope& operator=(const RootScope&) = delete;
    Handle add(Handle h) {
        checkInnermost();
        vm.pushTemp(h);
        return h;
    }
    // Root every handle in a snapshot vector at once — for the apply/sort methods that copy a
    // container's elements into a local vector and then run user code (fn / key / _lt_) that may
    // clear the source + allocate, which would otherwise sweep the not-yet-consumed snapshot entries.
    void addAll(const std::vector<Handle>& hs) {
        checkInnermost();
        for (Handle h : hs) vm.pushTemp(h);
    }

private:
    void checkInnermost() const { invariant(vm.innermostRootScope_ == this, "add to the innermost RootScope only"); }
    const RootScope* enclosing_;
};

// RAII: a fixed set of root slots that nested RootScopes cannot drop — for an accumulator updated from
// inside a callback. Slots start empty.
template <std::size_t N>
class AuxRoots {
public:
    explicit AuxRoots(KiritoVM& vm) : vm_(vm), slots_(N) { vm_.pushAuxRoots(&slots_); }
    // Destroyed in reverse order of construction only: another region's pop would drop this one and leave a pointer to
    // destroyed slots registered. Checked like RootScope's innermost rule, by invariant() (a destructor must not throw).
    ~AuxRoots() {
        invariant(!vm_.auxRoots_.empty() && vm_.auxRoots_.back() == &slots_, "destroy AuxRoots in reverse order only");
        vm_.popAuxRoots();
    }
    AuxRoots(const AuxRoots&) = delete;
    AuxRoots& operator=(const AuxRoots&) = delete;
    Handle& operator[](std::size_t i) {
        if (i >= N)
            throw KiritoError("AuxRoots: slot " + std::to_string(i) + " is out of range for " + std::to_string(N) +
                              " slots");
        return slots_[i];
    }

private:
    KiritoVM& vm_;
    std::vector<Handle> slots_;
};

// RAII: pause automatic garbage collection for a critical section and RESTORE the previous setting
// on scope exit (even when unwinding). Nests correctly — an inner scope restores the outer's state,
// not unconditionally "on". Use to batch allocations where a mid-run sweep would be wasteful; prefer
// `RootScope` / `PinnedHandle` (value.hpp) to keep *specific* values alive — reach for this only to
// suspend collection wholesale.
struct GcPauseScope {
    KiritoVM& vm;
    bool prev;
    explicit GcPauseScope(KiritoVM& v) : vm(v), prev(v.gcEnabled()) { vm.setGcEnabled(false); }
    ~GcPauseScope() { vm.setGcEnabled(prev); }
    GcPauseScope(const GcPauseScope&) = delete;
    GcPauseScope& operator=(const GcPauseScope&) = delete;
};

namespace detail {
// A String of bytes the interpreter knows to be UTF-8 (built from Strings, or checked already): no second check.
inline Handle makeKnownString(KiritoVM& vm, std::string utf8) {
    return vm.alloc(std::make_unique<StrVal>(KnownUtf8{}, std::move(utf8)));
}
}  // namespace detail

}  // namespace kirito

#endif
