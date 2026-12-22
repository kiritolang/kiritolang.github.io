#ifndef KIRITO_COLLECTIONS_HPP
#define KIRITO_COLLECTIONS_HPP

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "fum/unordered_map.hpp"
#include "arena.hpp"
#include "object.hpp"

namespace kirito {

// A Dict key / Set element must be hashable; throw the standard error otherwise. One source of truth
// for the guard repeated by DictVal::set/find and SetVal::add.
inline void requireHashable(const Object& o) {
    if (!o.hashable()) throw unhashableError(o.typeName());
}

// A key/element must be hashable AND equal to itself. A NaN Float is hashable but never equal to
// itself, so once inserted it can never be found, removed, or updated — silently breaking the
// container's key-uniqueness invariant (re-assigning a NaN key fabricates a duplicate entry). Reject
// it at the write boundary (Dict::set / Set::add). Float is the only hashable self-unequal value, so
// gating on kind() keeps this a pure double compare and never triggers a user-defined `_eq_`.
inline void requireUsableKey(const ObjectArena& arena, const Object& k) {
    requireHashable(k);
    if (k.kind() == ValueKind::Float && !k.equals(arena, k))
        throw KiritoError("NaN cannot be used as a Dict or Set key (it is never equal to itself)");
}

// Containers store element handles, so aliasing (and, later, cycles) work naturally. Methods that
// need the VM (getItem/setItem/getAttr) are declared here and defined in runtime.hpp once
// KiritoVM is complete; everything else is inline.

// Render a sequence/mapping with cycle guarding via the StringifyCtx active set (keyed on `this`),
// plus a depth bound so a very deeply nested (acyclic) structure throws instead of overflowing the
// native stack.
template <typename F>
inline std::string stringifyGuarded(const Object* self, StringifyCtx& ctx,
                                    const char* open, const char* close, F emit) {
    if (ctx.active.count(self)) return std::string(open) + "..." + close;
    if (++ctx.depth > kMaxValueNesting) { --ctx.depth; throw KiritoError("structure too deeply nested to stringify"); }
    ctx.active.insert(self);
    std::string out = open;
    out += emit();
    out += close;
    ctx.active.erase(self);
    --ctx.depth;
    return out;
}

class ListVal : public Object {
public:
    std::vector<Handle> elems;
    CardTable cards;   // dirty-card set over `elems` for the generational minor GC (card-marked type)

    // Barriered element writes: inserting a (possibly young) handle into a (possibly old) list records
    // the old->young edge AND marks the written slot's card. append/setElem write at a STABLE index, so
    // they mark just that card. insertElem SHIFTS [i,end), moving young children off their cards, so it
    // conservatively markAll()s when old (one full rescan next minor). Removal/reorder ops (pop/erase/
    // reverse/sort) also shift and must call gcReorderShift() — see below and their sites in runtime.hpp.
    std::size_t nativeBytes() const override { return elems.capacity() * sizeof(Handle); }
    void append(ObjectArena& arena, Handle h) {
        gcWriteBarrier(arena, this, h, elems.size());
        if (elems.size() < elems.capacity()) { elems.push_back(h); return; }
        const std::size_t before = ListVal::nativeBytes();   // the storage moves: an old list's growth counts
        elems.push_back(h);
        arena.notePayloadGrowth(*this, before);
    }
    void setElem(ObjectArena& arena, std::size_t i, Handle h) { gcWriteBarrier(arena, this, h, i); elems[i] = h; }
    void insertElem(ObjectArena& arena, std::size_t i, Handle h) {
        bool shifts = i < elems.size();
        const std::size_t before = ListVal::nativeBytes();
        elems.insert(elems.begin() + static_cast<std::ptrdiff_t>(i), h);
        arena.notePayloadGrowth(*this, before);
        gcWriteBarrier(arena, this, h, i);
        if (shifts && !gcYoung()) cards.markAll();   // [i,end) moved to new indices -> cards stale
    }
    // Call from any op that REORDERS existing elements (reverse/sort/erase-not-at-end/pop-not-at-end):
    // an old list may hold young children whose card bits now point at the wrong slots, so rescan all.
    // Young lists are traced in full anyway; end-pop/end-append don't shift and skip this.
    void gcReorderShift() { if (!gcYoung()) cards.markAll(); }
    // Single source for emptying a List: drop the elements AND reset the card table (an emptied list has
    // no children, so any dirty card is stale). Both Kirito `list.clear()` and the value.hpp wrapper call
    // this so the invariant matches Dict/Set clear() and isn't duplicated. (Leaving stale cards was
    // memory-safe — forEachDirtyRange clamps to the child count — but defeated the O(N) card fast path.)
    void clearElems() { elems.clear(); cards.clear(); }

    void gcMarkCard(std::size_t entryIndex) override { cards.mark(entryIndex); }
    void gcClearCards() override { cards.clear(); }
    void childrenInDirtyCards(std::vector<Handle>& out) const override {
        cards.forEachDirtyRange(elems.size(), [&](std::size_t lo, std::size_t hi) {
            for (std::size_t i = lo; i < hi; ++i) out.push_back(elems[i]);
        });
    }

    ValueKind kind() const override { return ValueKind::List; }
    std::string typeName() const override { return "List"; }
    bool truthy() const override { return !elems.empty(); }

    std::string str(StringifyCtx& ctx) const override {
        return stringifyGuarded(this, ctx, "[", "]", [&] {
            std::string s;
            for (std::size_t i = 0; i < elems.size(); ++i) {
                if (i) s += ", ";
                s += stringifyChild(ctx, elems[i]);
            }
            return s;
        });
    }
    bool equals(const ObjectArena& arena, const Object& other) const override {
        if (this == &other) return true;  // identity (handles self-reference)
        if (other.kind() != ValueKind::List) return false;
        const auto& o = static_cast<const ListVal&>(other);
        if (o.elems.size() != elems.size()) return false;
        EqualsGuard guard;
        for (std::size_t i = 0; i < elems.size(); ++i)
            if (!arena.deref(elems[i]).equals(arena, arena.deref(o.elems[i]))) return false;
        return true;
    }
    void children(std::vector<Handle>& out) const override {
        out.insert(out.end(), elems.begin(), elems.end());
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM&) override { return elems; }
    std::optional<int64_t> length(KiritoVM&) override { return static_cast<int64_t>(elems.size()); }

    Handle getItem(KiritoVM&, std::span<const Handle> keys) override;
    void setItem(KiritoVM&, std::span<const Handle> keys, Handle value) override;
    Handle slice(KiritoVM&, Handle start, Handle stop, Handle step) override;
    Handle binary(KiritoVM&, BinOp, Handle self, Handle rhs) override;  // ordering + concatenation (runtime.hpp)
    bool contains(KiritoVM&, Handle value) override;
    std::vector<std::string> inspectMembers() const override {
        // Parameter names mirror the actual makeMethod bindings (`value` for the
        // search/equality methods so `xs.count(value = 2)` etc. work as inspect advertises).
        return {"append(item)", "pop(index) -> item", "insert(index, item)", "remove(value)",
                "index(value, start, end) -> Integer", "count(value) -> Integer", "extend(iterable)",
                "reverse()", "sort(key = None, reverse = False)", "apply(fn) -> List",
                "copy() -> List", "clear()"};
    }
    Handle getAttr(KiritoVM&, Handle self, std::string_view name) override;
};

// The one equality rule for a Dict/Set key lookup, shared by Dict AND Set. It MUST agree with `==`
// (kiEquals, runtime.hpp), which tries BOTH operands' equality (`x == e or e == x`) so equality is
// symmetric regardless of which side carries the `_eq_`. So we try `stored == key` then `key ==
// stored` unconditionally: a stored native Integer doesn't recognize a probe BigInt but the BigInt
// recognizes the Integer; likewise a stored user instance with no `_eq_` doesn't recognize a probe
// instance whose `_eq_` accepts it. Gating the reverse try on a kind mismatch (the old bug) skipped
// exactly the same-kind instance case, making Set/Dict dedup order-dependent — `add(a); add(b)` and
// `add(b); add(a)` gave different sizes, and two `==`-equal keys could coexist. (A NaN can never
// reach this lookup: requireUsableKey rejects a NaN key at insert, since it is never `==` itself.)
//
// A pair with an instance goes to instanceKeysEqual (runtime.hpp), which needs the handles to ask `_eq_`.
inline bool instanceKeysEqual(const ObjectArena& arena, Handle stored, Handle key);
inline bool keysEqual(const ObjectArena& arena, Handle stored, Handle key) {
    if (stored == key) return true;
    const Object& s = arena.deref(stored);
    const Object& k = arena.deref(key);
    if (s.kind() == ValueKind::Instance) return instanceKeysEqual(arena, stored, key);
    if (s.equals(arena, k)) return true;
    return k.kind() == ValueKind::Instance ? instanceKeysEqual(arena, stored, key) : k.equals(arena, s);
}

// Reentrancy guard for the hash-bucketed Dict/Set. Probing a bucket runs the key's `_hash_`/`_eq_`,
// which is arbitrary Kirito code that may mutate the SAME container — reallocating the bucket map or
// the bucket vector and dangling a reference held across the probe (a use-after-free that corrupts
// the heap). A ProbeScope marks a probe in progress for the container's lifetime of the call; a
// mutating op refuses to run (a clean, catchable error) while a probe is active on that container, so
// no realloc can invalidate a live bucket reference mid-probe. Reads may nest freely (they don't
// realloc); only nested MUTATION during any probe is rejected.
struct ProbeScope {
    bool& flag;
    bool prev;
    explicit ProbeScope(bool& f) : flag(f), prev(f) { f = true; }
    ~ProbeScope() { flag = prev; }
    ProbeScope(const ProbeScope&) = delete;
    ProbeScope& operator=(const ProbeScope&) = delete;
};

// The hash index of a Dict or a Set: an open-addressing table from an entry's hash to its position in the
// dense entry array. `used_` counts every slot that is not empty, dead ones included: a probe ends only at an
// empty slot, so the load limit must hold for all of them. The entry count cannot stand in for it, since
// popitem()/pop() shrinks that and still leaves a dead slot.
class EntryIndex {
public:
    // The position of the entry with hash `h` that `matches(position)` accepts, or -1, and then `slot` is where
    // place() puts a new one. `matches` may run user code; the owner's ProbeScope keeps that from changing this.
    template <class Matches>
    std::ptrdiff_t find(std::size_t h, std::size_t& slot, Matches matches) const {
        const std::size_t mask = slots_.size() - 1;
        for (slot = h & mask; slots_[slot] != kEmpty; slot = (slot + 1) & mask)
            if (slots_[slot] != kDead && matches(static_cast<std::size_t>(slots_[slot]))) return slots_[slot];
        return -1;
    }
    void place(std::size_t slot, std::size_t position) {
        slots_[slot] = static_cast<int32_t>(position);
        ++used_;
    }
    void drop(std::size_t h, std::size_t position) {
        std::size_t slot = 0;
        find(h, slot, [&](std::size_t at) { return at == position; });
        slots_[slot] = kDead;
    }
    bool full() const { return used_ * 4 >= slots_.size() * 3; }
    std::size_t bytes() const { return slots_.capacity() * sizeof(int32_t); }
    void clear() {
        slots_.assign(kMinSize, kEmpty);
        used_ = 0;
    }
    // At most half full afterwards, so a rebuild pays for itself over the insertions up to the next one.
    template <class Entry, class IsLive>
    void rebuild(const std::vector<Entry>& entries, IsLive isLive) {
        std::size_t size = kMinSize;
        while (size < entries.size() * 2) size *= 2;
        slots_.assign(size, kEmpty);
        used_ = 0;
        for (std::size_t p = 0; p < entries.size(); ++p) {
            if (!isLive(entries[p])) continue;
            std::size_t slot = entries[p].hash & (size - 1);
            while (slots_[slot] != kEmpty) slot = (slot + 1) & (size - 1);
            place(slot, p);
        }
    }

private:
    static constexpr int32_t kEmpty = -1;
    static constexpr int32_t kDead = -2;
    static constexpr std::size_t kMinSize = 8;   // sizes are powers of two
    std::vector<int32_t> slots_ = std::vector<int32_t>(kMinSize, kEmpty);
    std::size_t used_ = 0;
};

// Hash-bucketed mapping. Keys must be hashable; lookup hashes then compares with the value
// protocol's equals within the bucket.
// The one error of every use of a key a Dict lacks: Kirito's d[k], Value::at on a Dict, and the C++ Dict::at, and with
// the `operation` in front, d.pop(k) and d.remove(k). `keyText` is String(key).
inline KiritoError dictMissingKey(const std::string& keyText, const std::string& operation = "") {
    return KiritoError((operation.empty() ? "" : operation + ": ") + "Dict has no key '" + keyText + "'");
}

class DictVal : public Object {
public:
    // Compact (Python-3.7) layout: a DENSE, INSERTION-ORDERED entry array + an open-addressing index
    // into it. Iteration is insertion order; deletes leave a TOMBSTONE (a blanked entry, key.generation
    // == 0) so surviving entries keep a STABLE index — which is what makes the CardTable over `entries`
    // valid across deletes (a shift would move a young child off its card -> UAF). Compaction (rare)
    // shifts positions and markAll()s.
    struct Entry { Handle key; Handle value; std::size_t hash; };
    std::vector<Entry> entries;   // dense; entries.size() == count + tombstones
    EntryIndex index;             // holds live entries only
    std::size_t count = 0;        // live entries
    std::size_t tombstones = 0;   // dead (blanked) entries in `entries`
    CardTable cards;              // dirty-card set over `entries`
    mutable bool probing_ = false;   // a probe (runs user _hash_/_eq_) is in flight — reject nested mutation

    ValueKind kind() const override { return ValueKind::Dict; }
    std::size_t nativeBytes() const override { return entries.capacity() * sizeof(Entry) + index.bytes(); }
    std::string typeName() const override { return "Dict"; }
    bool truthy() const override { return count > 0; }

    // The position of the live entry for `key` (whose hash is `h`), or -1 and the slot to insert it at.
    // May run a user _eq_ via keysEqual.
    std::ptrdiff_t probe(const ObjectArena& arena, Handle key, std::size_t h, std::size_t& slot) const {
        return index.find(h, slot, [&](std::size_t at) {
            return entries[at].hash == h && keysEqual(arena, entries[at].key, key);
        });
    }
    // Rebuild `index`. When `compact`, first drop tombstoned entries (shifting positions -> markAll).
    // Amortized O(n).
    void reindex(bool compact) {
        if (compact && tombstones) {
            std::erase_if(entries, [](const Entry& e) { return e.key.generation == 0; });
            tombstones = 0;
            if (!gcYoung()) cards.markAll();   // entry positions shifted -> old cards no longer describe them
        }
        index.rebuild(entries, [](const Entry& e) { return e.key.generation != 0; });
    }

    void set(ObjectArena& arena, Handle key, Handle value) {
        const Object& k = arena.deref(key);
        requireUsableKey(arena, k);
        std::size_t h = k.bucketHash(arena.hashSeed());  // may run _hash_; done before any entry reference is cached
        if (probing_) throw KiritoError("Dict changed size during a key comparison");
        ProbeScope guard(probing_);
        std::size_t slot = 0;
        std::ptrdiff_t pos = probe(arena, key, h, slot);   // may run _eq_ (nested mutation rejected)
        if (pos >= 0) {   // key present: update the value in place (stable index -> mark its card)
            gcWriteBarrier(arena, this, value, static_cast<std::size_t>(pos));
            entries[static_cast<std::size_t>(pos)].value = value;
            return;
        }
        // insert: append the entry only AFTER the probe, so a GC fired by _hash_/_eq_ saw a consistent
        // dict (the append below is a C++ vector op, never a Kirito allocation, so no GC lands mid-write).
        std::size_t np = entries.size();
        const std::size_t before = DictVal::nativeBytes();
        entries.push_back(Entry{key, value, h});
        index.place(slot, np);
        ++count;
        gcWriteBarrier(arena, this, key, np);
        gcWriteBarrier(arena, this, value, np);
        if (index.full()) reindex(tombstones * 2 >= entries.size());
        arena.notePayloadGrowth(*this, before);
    }
    const Handle* find(const ObjectArena& arena, Handle key) const {
        const Object& k = arena.deref(key);
        requireHashable(k);
        std::size_t h = k.bucketHash(arena.hashSeed());
        ProbeScope guard(probing_);  // read: block nested mutation from a reentrant _eq_
        std::size_t slot = 0;
        std::ptrdiff_t pos = probe(arena, key, h, slot);
        return pos >= 0 ? &entries[static_cast<std::size_t>(pos)].value : nullptr;
    }
    std::vector<Handle> keys() const {
        std::vector<Handle> out; out.reserve(count);
        for (const Entry& e : entries) if (e.key.generation != 0) out.push_back(e.key);
        return out;
    }
    // Key/value pairs, for C++ consumers that need both (e.g. urlencode). Insertion order.
    std::vector<std::pair<Handle, Handle>> pairs() const {
        std::vector<std::pair<Handle, Handle>> out; out.reserve(count);
        for (const Entry& e : entries) if (e.key.generation != 0) out.emplace_back(e.key, e.value);
        return out;
    }

    std::string str(StringifyCtx& ctx) const override {
        return stringifyGuarded(this, ctx, "{", "}", [&] {
            ProbeScope pguard(probing_);  // stringifyChild runs a contained value's _str_, which can
                                          // mutate THIS dict and realloc `entries` — reject it (catchable)
                                          // instead of a heap-use-after-free.
            std::string s;
            bool first = true;
            for (const Entry& e : entries) {
                if (e.key.generation == 0) continue;
                if (!first) s += ", ";
                first = false;
                s += stringifyChild(ctx, e.key);
                s += ": ";
                s += stringifyChild(ctx, e.value);
            }
            return s;
        });
    }
    bool equals(const ObjectArena& arena, const Object& other) const override {
        if (this == &other) return true;
        if (other.kind() != ValueKind::Dict) return false;
        const auto& o = static_cast<const DictVal&>(other);
        if (o.count != count) return false;
        EqualsGuard guard;
        ProbeScope pguard(probing_);  // we iterate THIS's live entries; a reentrant _eq_ (run by o.find)
                                      // that mutates/clears this dict mid-compare must be rejected, not UAF
        for (const Entry& e : entries) {
            if (e.key.generation == 0) continue;
            const Handle* ov = o.find(arena, e.key);
            if (!ov || !arena.deref(e.value).equals(arena, arena.deref(*ov))) return false;
        }
        return true;
    }
    void children(std::vector<Handle>& out) const override {
        for (const Entry& e : entries) if (e.key.generation != 0) { out.push_back(e.key); out.push_back(e.value); }
    }
    // Card virtuals — dirty-range rescan over `entries`, sharing children's per-entry emit (key then value).
    void gcMarkCard(std::size_t entryIndex) override { cards.mark(entryIndex); }
    void gcClearCards() override { cards.clear(); }
    void childrenInDirtyCards(std::vector<Handle>& out) const override {
        cards.forEachDirtyRange(entries.size(), [&](std::size_t lo, std::size_t hi) {
            for (std::size_t i = lo; i < hi; ++i)
                if (entries[i].key.generation != 0) { out.push_back(entries[i].key); out.push_back(entries[i].value); }
        });
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM&) override { return keys(); }
    std::optional<int64_t> length(KiritoVM&) override { return static_cast<int64_t>(count); }

    // Tombstone the live entry at `pos`: drop it from the index, blank the entry (dropping its old->young
    // edges), shrink count. No card mark — removing an edge never needs remembering.
    void tombstone(std::size_t pos) {
        index.drop(entries[pos].hash, pos);
        entries[pos].key = Handle{};
        entries[pos].value = Handle{};
        ++tombstones;
        --count;
    }

    // Remove the entry for `key` and return its value (nullopt: no such entry). A single probe: looking the key
    // up twice would run its _hash_/_eq_ again, and that may drop the value in between.
    std::optional<Handle> take(ObjectArena& arena, Handle key) {
        const Object& k = arena.deref(key);
        requireHashable(k);   // reject an unhashable key with the SAME message as set/find (A06-1),
                              // not a silent false that surfaces downstream as a misleading "key not found"
        std::size_t h = k.bucketHash(arena.hashSeed());
        if (probing_) throw KiritoError("Dict changed size during a key comparison");
        ProbeScope guard(probing_);
        std::size_t slot = 0;
        std::ptrdiff_t pos = probe(arena, key, h, slot);
        if (pos < 0) return std::nullopt;
        const Handle value = entries[static_cast<std::size_t>(pos)].value;
        tombstone(static_cast<std::size_t>(pos));
        if (tombstones * 2 >= entries.size() && tombstones > 8) reindex(/*compact=*/true);
        return value;
    }
    bool remove(ObjectArena& arena, Handle key) { return take(arena, key).has_value(); }

    // Remove and return the LAST (key, value) — Python `popitem` order. Takes the entry by POSITION
    // rather than looking its key back up, so it is O(1) and needs no key equality at all.
    // SetVal::popArbitrary is the same.
    std::pair<Handle, Handle> popArbitrary() {
        if (probing_) throw KiritoError("Dict changed size during a key comparison");
        std::size_t i = entries.size();
        while (i > 0 && entries[i - 1].key.generation == 0) --i;   // skip trailing tombstones
        if (i == 0) throw KiritoError("popitem: dictionary is empty");
        --i;                                                        // the last LIVE entry
        std::pair<Handle, Handle> kv{entries[i].key, entries[i].value};
        index.drop(entries[i].hash, i);
        std::size_t trailingDead = entries.size() - i - 1;          // dead entries after the live one
        entries.resize(i);                                          // physically drop them all -> tail stays tight
        --count;
        tombstones -= trailingDead;
        if (count == 0) clear();                                    // drained: only tombstones are left
        return kv;
    }

    // Empty the dict. Guarded like every mutator: a reentrant _hash_/_eq_ clearing mid-probe would free
    // `entries`/`index` a live C++ probe loop holds by reference.
    void clear() {
        if (probing_) throw KiritoError("Dict changed size during a key comparison");
        entries.clear();
        index.clear();
        count = 0;
        tombstones = 0;
        cards.clear();
    }

    Handle getItem(KiritoVM&, std::span<const Handle> keys) override;
    void setItem(KiritoVM&, std::span<const Handle> keys, Handle value) override;
    bool contains(KiritoVM&, Handle key) override;  // key membership
    std::vector<std::string> inspectMembers() const override {
        return {"keys() -> List", "values() -> List", "items() -> List", "get(key, default = None)",
                "pop(key, default)", "remove(key)", "setdefault(key, default = None)",
                "update(other)", "popitem() -> List", "apply(fn) -> Dict", "copy() -> Dict", "clear()"};
    }
    Handle getAttr(KiritoVM&, Handle self, std::string_view name) override;
};

// Hash-bucketed set of unique values.
class SetVal : public Object {
public:
    // Same dense insertion-ordered layout as DictVal, without the value column. See DictVal for the
    // rationale (tombstoned deletes -> stable indices -> a valid CardTable over `entries`).
    struct Entry { Handle value; std::size_t hash; };
    std::vector<Entry> entries;
    EntryIndex index;
    std::size_t count = 0;
    std::size_t tombstones = 0;
    CardTable cards;
    mutable bool probing_ = false;

    ValueKind kind() const override { return ValueKind::Set; }
    std::size_t nativeBytes() const override { return entries.capacity() * sizeof(Entry) + index.bytes(); }
    std::string typeName() const override { return "Set"; }
    bool truthy() const override { return count > 0; }

    std::ptrdiff_t probe(const ObjectArena& arena, Handle value, std::size_t h, std::size_t& slot) const {
        return index.find(h, slot, [&](std::size_t at) {
            return entries[at].hash == h && keysEqual(arena, entries[at].value, value);
        });
    }
    void reindex(bool compact) {
        if (compact && tombstones) {
            std::erase_if(entries, [](const Entry& e) { return e.value.generation == 0; });
            tombstones = 0;
            if (!gcYoung()) cards.markAll();
        }
        index.rebuild(entries, [](const Entry& e) { return e.value.generation != 0; });
    }

    bool add(ObjectArena& arena, Handle value) {
        const Object& v = arena.deref(value);
        requireUsableKey(arena, v);
        std::size_t h = v.bucketHash(arena.hashSeed());
        if (probing_) throw KiritoError("Set changed size during a value comparison");
        ProbeScope guard(probing_);
        std::size_t slot = 0;
        if (probe(arena, value, h, slot) >= 0) return false;
        std::size_t np = entries.size();
        const std::size_t before = SetVal::nativeBytes();
        entries.push_back(Entry{value, h});
        index.place(slot, np);
        ++count;
        gcWriteBarrier(arena, this, value, np);
        if (index.full()) reindex(tombstones * 2 >= entries.size());
        arena.notePayloadGrowth(*this, before);
        return true;
    }
    bool remove(ObjectArena& arena, Handle value) {
        const Object& v = arena.deref(value);
        requireHashable(v);   // an unhashable value throws (as Dict does), not a silent no-op (SSOT)
        std::size_t h = v.bucketHash(arena.hashSeed());
        if (probing_) throw KiritoError("Set changed size during a value comparison");
        ProbeScope guard(probing_);
        std::size_t slot = 0;
        std::ptrdiff_t pos = probe(arena, value, h, slot);
        if (pos < 0) return false;
        Entry& dead = entries[static_cast<std::size_t>(pos)];
        index.drop(dead.hash, static_cast<std::size_t>(pos));
        dead.value = Handle{};
        ++tombstones; --count;
        if (tombstones * 2 >= entries.size() && tombstones > 8) reindex(true);
        return true;
    }
    bool contains(const ObjectArena& arena, Handle value) const {
        const Object& v = arena.deref(value);
        requireHashable(v);   // an unhashable value throws (as Dict `in` does), not a silent False (SSOT)
        std::size_t h = v.bucketHash(arena.hashSeed());
        ProbeScope guard(probing_);  // read: block nested mutation from a reentrant _eq_
        std::size_t slot = 0;
        return probe(arena, value, h, slot) >= 0;
    }
    std::vector<Handle> items() const {
        std::vector<Handle> out; out.reserve(count);
        for (const Entry& e : entries) if (e.value.generation != 0) out.push_back(e.value);
        return out;
    }

    void clear() {
        if (probing_) throw KiritoError("Set changed size during a value comparison");
        entries.clear();
        index.clear();
        count = 0;
        tombstones = 0;
        cards.clear();
    }
    // Remove and return the LAST element (throws on empty). By POSITION (no key lookup), so it is O(1).
    // Trims trailing tombstones to stay O(N).
    Handle popArbitrary() {
        if (probing_) throw KiritoError("Set changed size during a value comparison");
        std::size_t i = entries.size();
        while (i > 0 && entries[i - 1].value.generation == 0) --i;
        if (i == 0) throw KiritoError("pop from an empty Set");
        --i;
        Handle v = entries[i].value;
        index.drop(entries[i].hash, i);
        std::size_t trailingDead = entries.size() - i - 1;
        entries.resize(i);
        --count;
        tombstones -= trailingDead;
        if (count == 0) clear();
        return v;
    }

    std::string str(StringifyCtx& ctx) const override {
        if (count == 0) return "Set()";   // "{}" is the empty Dict
        return stringifyGuarded(this, ctx, "{", "}", [&] {
            ProbeScope pguard(probing_);  // a contained value's _str_ can mutate THIS set and realloc
                                          // `entries` — reject it, don't UAF.
            std::string s;
            bool first = true;
            for (const Entry& e : entries) {
                if (e.value.generation == 0) continue;
                if (!first) s += ", ";
                first = false;
                s += stringifyChild(ctx, e.value);
            }
            return s;
        });
    }
    bool equals(const ObjectArena& arena, const Object& other) const override {
        if (this == &other) return true;
        if (other.kind() != ValueKind::Set) return false;
        const auto& o = static_cast<const SetVal&>(other);
        if (o.count != count) return false;
        EqualsGuard guard;
        ProbeScope pguard(probing_);  // we iterate THIS's live entries; a reentrant _eq_ (run by
                                      // o.contains) that clears this set mid-compare must be rejected
        for (const Entry& e : entries)
            if (e.value.generation != 0 && !o.contains(arena, e.value)) return false;
        return true;
    }
    void children(std::vector<Handle>& out) const override {
        for (const Entry& e : entries) if (e.value.generation != 0) out.push_back(e.value);
    }
    void gcMarkCard(std::size_t entryIndex) override { cards.mark(entryIndex); }
    void gcClearCards() override { cards.clear(); }
    void childrenInDirtyCards(std::vector<Handle>& out) const override {
        cards.forEachDirtyRange(entries.size(), [&](std::size_t lo, std::size_t hi) {
            for (std::size_t i = lo; i < hi; ++i)
                if (entries[i].value.generation != 0) out.push_back(entries[i].value);
        });
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM&) override { return items(); }
    std::optional<int64_t> length(KiritoVM&) override { return static_cast<int64_t>(count); }
    bool contains(KiritoVM&, Handle value) override;

    std::vector<std::string> inspectMembers() const override {
        return {"add(value)", "discard(value)", "remove(value)", "contains(value) -> Bool",
                "pop() -> value", "union(other) -> Set", "intersection(other) -> Set",
                "difference(other) -> Set", "symmetricdifference(other) -> Set",
                "issubset(other) -> Bool", "issuperset(other) -> Bool", "isdisjoint(other) -> Bool",
                "apply(fn) -> Set", "copy() -> Set", "clear()"};
    }
    Handle getAttr(KiritoVM&, Handle self, std::string_view name) override;
    // Set algebra via the operators Kirito has: `-` (difference) and `<`/`<=`/`>`/`>=` (proper-/
    // subset, proper-/superset). (Kirito has no |/&/^ tokens; union/intersection/symmetricdifference
    // remain methods. `==`/`!=` go through equals().)
    Handle binary(KiritoVM&, BinOp op, Handle self, Handle rhs) override;
};

}  // namespace kirito

#endif
