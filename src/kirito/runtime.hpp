#ifndef KIRITO_RUNTIME_HPP
#define KIRITO_RUNTIME_HPP

#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <utility>

#include "ast.hpp"
#include "builtins.hpp"
#include "class_value.hpp"
#include "collections.hpp"
#include "function.hpp"
#include "lexer.hpp"
#include "module.hpp"
#include "native.hpp"
#include "wide_int.hpp"
#include "object.hpp"
#include "parser.hpp"
#include "stdlib_io.hpp"
#include "stdlib_path.hpp"
#include "stdlib_math.hpp"
#include "stdlib_random.hpp"
#include "stdlib_matrix.hpp"
#include "stdlib_json.hpp"
#include "stdlib_net.hpp"
#include "stdlib_serialize.hpp"
#include "stdlib_sys.hpp"
#include "stdlib_time.hpp"
#include "stdlib_dump.hpp"
#include "stdlib_zlib.hpp"
#include "stdlib_hash.hpp"
#include "stdlib_crypto.hpp"
#include "stdlib_int.hpp"
#include "stdlib_regex.hpp"
#include "stdlib_kimodules.hpp"
#include "vm.hpp"

// Definitions that need a complete KiritoVM (and the front end): they live here, included last,
// so the per-component headers stay free of upward dependencies.

namespace kirito {

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the compiler/VM/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

// --- generational write barrier (declared in object.hpp) ------------------------------------
// Record an old->young edge so a minor GC will not free a still-reachable young object. Placed
// inside the core value mutators, so it fires for both the interpreter and the C++ API. Hot path:
// a YOUNG container early-outs on one byte test (fresh call scopes, freshly-built containers). Only
// an OLD container that gains a YOUNG value enrols in the remembered set — and only once per cycle.
inline void gcWriteBarrier(ObjectArena& arena, Object* container, Handle value) {
    if (container->gcYoung() || container->gcRemembered()) return;
    if (value.generation == 0) return;                  // null/sentinel handle: points to nothing
    if (arena.deref(value).gcYoung()) arena.remember(container);
}
// Card-aware form (List/Dict/Set). Marks the written entry's card AND remembers. Must NOT early-out on
// gcRemembered() before marking (else a later write to a different card in the same cycle is lost); a
// young container still early-outs (a minor traces it in full anyway, and young objects never carry
// cards). `remember()` keeps its own idempotent flag, so the container is enrolled at most once.
inline void gcWriteBarrier(ObjectArena& arena, Object* container, Handle value, std::size_t entryIndex) {
    if (container->gcYoung()) return;
    if (value.generation == 0) return;
    if (arena.deref(value).gcYoung()) {
        container->gcMarkCard(entryIndex);
        arena.remember(container);
    }
}
// (There is deliberately NO arena-less overload. One existed, resolving the arena via activeVM() —
// the most recently CONSTRUCTED live VM on this thread, which is not necessarily the one that owns
// `container`. With two VMs on one thread — which the embedding API explicitly allows — it would ask
// VM_B about a handle from VM_A: a spurious "dangling handle"/"stale generation" throw from a plain
// setAttr, or, when the slot and generation happened to collide, a silently wrong young/old answer
// that skipped remember() and let VM_A's next minor free a still-reachable value. Every mutator now
// takes the owning arena from its caller, who alone knows it. v1.15 A05-1.)

// kMaxRepeat (the ~256 MB repetition/padding cap) is defined in common.hpp so bytes.hpp shares it.

// Forward decl (defined near installBuiltins): fully iterate `src`, rooting every element in `rs` so
// an allocating callback/rehash mid-loop can't sweep an unconsumed element. Used by both the built-in
// type methods (below) and the free builtins, so the rooting is single-sourced.
inline std::vector<Handle> rootedIterate(KiritoVM& vm, Handle src, RootScope& rs, const char* err);
// Stream a source element-by-element to `fn` (returns false to stop early), rooting each; lazy sources
// stream O(1), eager sources materialize once. Defined after the lazy sequence types. (Template, so the
// forward declaration must precede its early users — extend/join.)
template <class F> inline void streamIterate(KiritoVM& vm, Handle src, const char* err, F&& fn);

// Generator protocol helpers (defined after typeMatches). isStopIteration: is `h` the built-in
// StopIteration sentinel a generator's _next_ raises to signal exhaustion? drainLazy: eagerly pull a
// LazyIterator to a rooted vector (the lazy->eager bridge used by rootedIterate and each native lazy
// type's eager iterate()).
inline bool typeMatches(KiritoVM& vm, Handle value, const std::string& typeName);
inline bool isInstanceOf(KiritoVM& vm, Handle value, Handle typeH);
inline bool isStopIteration(KiritoVM& vm, Handle h);
inline std::vector<Handle> drainLazy(KiritoVM& vm, LazyIterator& it, RootScope& elemRoots,
                                     std::size_t limit = std::numeric_limits<std::size_t>::max());

inline void LazyIterator::pushRoots(KiritoVM& vm) {
    held_.clear();
    roots(held_);
    vm.pushAuxRoots(&held_);
}

// Keeps everything a lazy source holds alive while something allocates. Re-enter it for every pull: a
// pull may create nested iterators that an earlier scope could not know about.
class LazyRootScope {
public:
    template <class Source>
    LazyRootScope(KiritoVM& vm, Source& source) : vm_(vm), mark_(vm.auxRootMark()) { add(source); }
    ~LazyRootScope() { vm_.popAuxRootsTo(mark_); }
    LazyRootScope(const LazyRootScope&) = delete;
    LazyRootScope& operator=(const LazyRootScope&) = delete;

private:
    template <class Source>
    void add(Source& source) {
        // A throw here (out of memory) skips the destructor, so drop what was registered so far.
        try { source.pushRoots(vm_); } catch (...) { vm_.popAuxRootsTo(mark_); throw; }
    }
    KiritoVM& vm_;
    std::size_t mark_;
};

// Forward decl (defined near applyBinaryOp): the single dispatch for calling any callable with
// already-evaluated positional + named args. makeBoundMethod routes through it so a bound method
// backed by a NATIVE function still honours keyword args / defaults / arity (not positional-only).
inline Handle applyCall(KiritoVM& vm, Handle callee, std::span<const Handle> positional,
                        std::span<const NamedArg> named, std::size_t hiddenLeading = 0);

// --- numeric helpers ------------------------------------------------------------------------

inline bool isNumeric(const Object& o) {
    return o.kind() == ValueKind::Integer || o.kind() == ValueKind::Float;
}
inline double asDouble(const Object& o) {
    return o.kind() == ValueKind::Integer
               ? static_cast<double>(static_cast<const IntVal&>(o).value())
               : static_cast<const FloatVal&>(o).value();
}
inline bool floatEqual(double l, double r) {
    // EXACT IEEE-754 equality: NaN != NaN (not even itself), inf == inf, 0.0 == -0.0.
    // `==`/`!=` thus agree with `<`/`>` (trichotomy holds) and with hashing, so distinct-but-close
    // floats no longer collide as Set/Dict keys. For "approximately equal", use the .compare(other,
    // rel_tol=, abs_tol=) method on Integer/Float.
    return l == r;
}
// (floatClose — the numeric .compare() tolerance — now lives in common.hpp so the stdlib modules,
// compiled before this header, can share the one implementation.)
// Exact ordering of two numeric Objects (Integer/Float in any mix): -1/0/+1, or 2 for UNORDERED (a
// NaN operand). Integer↔Integer and Integer↔Float compare without precision loss (see compareIntFloat);
// only Float↔Float uses the native double order. Shared by numericBinary's `<,<=,>,>=` and kiLessThan.
inline int numericCompare(const Object& a, const Object& b) {
    bool ai = a.kind() == ValueKind::Integer, bi = b.kind() == ValueKind::Integer;
    if (ai && bi) {
        int64_t x = static_cast<const IntVal&>(a).value(), y = static_cast<const IntVal&>(b).value();
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    if (ai) return compareIntFloat(static_cast<const IntVal&>(a).value(), static_cast<const FloatVal&>(b).value());
    if (bi) {
        int c = compareIntFloat(static_cast<const IntVal&>(b).value(), static_cast<const FloatVal&>(a).value());
        return c == 2 ? 2 : -c;                            // flip the sense; UNORDERED stays UNORDERED
    }
    double x = static_cast<const FloatVal&>(a).value(), y = static_cast<const FloatVal&>(b).value();
    if (x != x || y != y) return 2;                        // either NaN -> unordered
    return x < y ? -1 : (x > y ? 1 : 0);
}

// Shared arithmetic dispatch for Integer/Float. Integer⊕Integer stays Integer (except `/`),
// any Float promotes to Float, and `/` always yields Float.
inline Handle numericBinary(KiritoVM& vm, BinOp op, Handle aH, Handle bH) {
    const Object& a = vm.arena().deref(aH);
    const Object& b = vm.arena().deref(bH);
    // Both operands must be numeric. The operator path only reaches here via a numeric left
    // operand's binary(), but builtins (pow / round / divmod) call this directly with raw args, so
    // a non-numeric `a` is possible — guard it, otherwise asDouble() would downcast it to FloatVal
    // (type-confusion UB) instead of throwing a clean error.
    if (!isNumeric(a) || !isNumeric(b)) {
        bool cmp = op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge;
        const Object& bad = !isNumeric(a) ? a : b;
        const Object& other = !isNumeric(a) ? b : a;
        throw KiritoError("unsupported operand type '" + bad.typeName() + "' for " +
                          (cmp ? "comparison" : "arithmetic") + " with '" + other.typeName() + "'");
    }

    if (op == BinOp::Div) {
        double db = asDouble(b);
        if (db == 0.0) throw KiritoError("division by zero");
        return vm.makeFloat(asDouble(a) / db);
    }

    // Integer-vs-Integer is the common hot case: compare/arith directly in int64 (no double round-
    // trip, so large magnitudes compare exactly and it's faster).
    if (a.kind() == ValueKind::Integer && b.kind() == ValueKind::Integer) {
        int64_t x = static_cast<const IntVal&>(a).value();
        int64_t y = static_cast<const IntVal&>(b).value();
        switch (op) {
            case BinOp::Lt: { return vm.makeBool(x < y); } break;
            case BinOp::Le: { return vm.makeBool(x <= y); } break;
            case BinOp::Gt: { return vm.makeBool(x > y); } break;
            case BinOp::Ge: { return vm.makeBool(x >= y); } break;
            case BinOp::Add: { return vm.makeInt(checkedAdd(x, y)); } break;
            case BinOp::Sub: { return vm.makeInt(checkedSub(x, y)); } break;
            case BinOp::Mul: { return vm.makeInt(checkedMul(x, y)); } break;
            case BinOp::FloorDiv: {
                if (y == 0) throw KiritoError("integer division by zero");
                return vm.makeInt(checkedFloorDiv(x, y));
            } break;
            case BinOp::Mod: {
                if (y == 0) throw KiritoError("integer modulo by zero");
                return vm.makeInt(floorMod(x, y));
            } break;
            case BinOp::Pow: {
                if (y < 0) {
                    if (x == 0) throw KiritoError("zero cannot be raised to a negative power");
                    return vm.makeFloat(std::pow(static_cast<double>(x), static_cast<double>(y)));
                }
                return vm.makeInt(checkedPow(x, y));
            } break;
            default: { } break;
        }
    }

    // Mixed Integer/Float ordering: compare EXACTLY (a NaN operand -> all four false, IEEE-correct).
    if (op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge) {
        int c = numericCompare(a, b);
        switch (op) {
            case BinOp::Lt: return vm.makeBool(c == -1);
            case BinOp::Le: return vm.makeBool(c == -1 || c == 0);
            case BinOp::Gt: return vm.makeBool(c == 1);
            case BinOp::Ge: return vm.makeBool(c == 1 || c == 0);
            default: break;
        }
    }

    {
        // At least one operand is a Float (Integer×Integer was handled above): promote and compute.
        double x = asDouble(a), y = asDouble(b);
        switch (op) {
            case BinOp::Add: { return vm.makeFloat(x + y); } break;
            case BinOp::Sub: { return vm.makeFloat(x - y); } break;
            case BinOp::Mul: { return vm.makeFloat(x * y); } break;
            case BinOp::FloorDiv: {
                if (y == 0.0) throw KiritoError("float division by zero");
                return vm.makeFloat(floorDivD(x, y));
            } break;
            case BinOp::Mod: {
                if (y == 0.0) throw KiritoError("float modulo by zero");
                return vm.makeFloat(floorModD(x, y));
            } break;
            case BinOp::Pow: {
                // Match math.pow's domain policy (a NaN operand passes through): 0**-n (= 1/0) and a
                // negative base to a fractional power both RAISE instead of silently yielding inf/NaN.
                if (!std::isnan(x) && !std::isnan(y)) {
                    if (x == 0.0 && y < 0.0) throw KiritoError("zero cannot be raised to a negative power");
                    if (x < 0.0 && y != std::floor(y)) throw KiritoError("a negative base cannot be raised to a fractional power");
                }
                return vm.makeFloat(std::pow(x, y));
            } break;
            default: { } break;
        }
    }
    throw KiritoError("unsupported numeric operator");
}

// --- IntVal / FloatVal out-of-line members ---------------------------------------------------

inline bool IntVal::equals(const ObjectArena&, const Object& other) const {
    if (other.kind() == ValueKind::Integer) return value_ == static_cast<const IntVal&>(other).value();
    if (other.kind() == ValueKind::Float)  // EXACT (no lossy (double)int): 2^53+1 != the float 2^53
        return intFloatEqual(value_, static_cast<const FloatVal&>(other).value());
    return false;
}
inline Handle IntVal::binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) {
    // `Integer * seq` is sequence repetition (either order is allowed) — defer to the sequence,
    // whose `*` already takes an Integer count. Covers List/Array/String/Bytes (3 * "ab" == "ababab").
    if (op == BinOp::Mul) {
        Object& r = vm.arena().deref(rhs);
        ValueKind rk = r.kind();
        if (rk == ValueKind::List || rk == ValueKind::Array || rk == ValueKind::String ||
            dynamic_cast<const BytesVal*>(&r))  // Bytes is a NativeClass (kind == Instance)
            return r.binary(vm, BinOp::Mul, rhs, self);
    }
    return numericBinary(vm, op, self, rhs);
}
inline Handle IntVal::unary(KiritoVM& vm, UnOp op, Handle) {
    if (op == UnOp::Neg) return vm.makeInt(checkedNeg(value_));
    throw KiritoError("Integer does not support this unary operator");
}

inline bool FloatVal::equals(const ObjectArena&, const Object& other) const {
    if (other.kind() == ValueKind::Float) return floatEqual(value_, static_cast<const FloatVal&>(other).value());
    if (other.kind() == ValueKind::Integer)  // EXACT (no lossy (double)int), symmetric with IntVal::equals
        return intFloatEqual(static_cast<const IntVal&>(other).value(), value_);
    return false;
}
inline HashValue FloatVal::hash() const {
    // An integral Float that denotes an exact int64 must hash identically to that Integer, so `==`
    // agrees with hashing (Set/Dict membership). The range must match intFloatEqual EXACTLY: [-2^63, 2^63)
    // (NaN/±inf fall through to the double hash — inf == floor(inf) but is out of range).
    if (value_ == std::floor(value_) && doubleFitsInt64(value_))
        return hashmix::hashInt(static_cast<int64_t>(value_));
    return hashmix::hashDouble(value_);
}
inline Handle FloatVal::binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) {
    return numericBinary(vm, op, self, rhs);
}
inline Handle FloatVal::unary(KiritoVM& vm, UnOp op, Handle) {
    if (op == UnOp::Neg) return vm.makeFloat(-value_);
    throw KiritoError("Float does not support this unary operator");
}

// `.compare(other, rel_tol=1e-9, abs_tol=0.0) -> Bool` — approximate equality (rel/abs tolerance)
// shared by Integer and Float, since `==` is now exact IEEE-754. The receiver is captured
// so the GC keeps it alive while the bound method exists; the signature gives keyword args + inspect.
inline Handle makeNumericCompare(KiritoVM& vm, Handle self) {
    RootScope rs(vm);
    return vm.alloc(std::make_unique<NativeFunction>(
        "compare", toleranceSig(vm, rs), "Bool",
        [self](KiritoVM& v, std::span<const Handle> a) -> Handle {
            const Object& other = v.arena().deref(a[0]);
            if (!isNumeric(other))
                throw KiritoError("compare() expects a number, not '" + other.typeName() + "'");
            const Object& rel = v.arena().deref(a[1]);
            const Object& abst = v.arena().deref(a[2]);
            if (!isNumeric(rel) || !isNumeric(abst))
                throw KiritoError("compare() rel_tol and abs_tol must be numbers");
            if (!(asDouble(rel) >= 0.0) || !(asDouble(abst) >= 0.0))   // also rejects NaN
                throw KiritoError("compare() rel_tol and abs_tol must be non-negative, got " +
                                  v.stringify(a[1]) + " and " + v.stringify(a[2]));
            const Object& selfO = v.arena().deref(self);
            // Both Integer: take the difference EXACTLY (unsigned, so opposite-sign extremes don't
            // overflow) instead of rounding each to double first — otherwise two int64 that differ by 1
            // above 2^53 collapse to the same double and compare "close" even at zero tolerance, the one
            // spot in the numeric stack that would disagree with exact ==/</>. The tolerance formula is
            // unchanged: close iff |a-b| <= max(relTol*max(|a|,|b|), absTol).
            if (selfO.kind() == ValueKind::Integer && other.kind() == ValueKind::Integer) {
                int64_t ia = static_cast<const IntVal&>(selfO).value();
                int64_t ib = static_cast<const IntVal&>(other).value();
                const uint64_t ua = static_cast<uint64_t>(ia), ub = static_cast<uint64_t>(ib);
                const uint64_t d = ia > ib ? ua - ub : ub - ua;
                double bound = std::max(asDouble(rel) * std::max(std::fabs(static_cast<double>(ia)),
                                                                 std::fabs(static_cast<double>(ib))),
                                        asDouble(abst));
                return v.makeBool(static_cast<double>(d) <= bound);
            }
            return v.makeBool(floatClose(asDouble(selfO), asDouble(other),
                                         asDouble(rel), asDouble(abst)));
        },
        std::vector<Handle>{self}));
}
inline Handle IntVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    if (name == "compare") return makeNumericCompare(vm, self);
    return Object::getAttr(vm, self, name);
}
inline std::vector<std::string> IntVal::inspectMembers() const {
    return {"compare(other, rel_tol = 1e-09, abs_tol = 0.0) -> Bool"};
}
inline Handle FloatVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    if (name == "compare") return makeNumericCompare(vm, self);
    // repr() -> the shortest decimal String that parses back to this exact Float (via the shared
    // floatToRoundtrip, the same formatter json/dump use). String(x) stays display-oriented (%.15g,
    // may lose a digit); repr() is the round-trippable form for data serialization (e.g. CSV).
    if (name == "repr")
        return vm.alloc(std::make_unique<NativeFunction>(
            "repr", std::vector<NativeParam>{}, "String",
            [self](KiritoVM& v, std::span<const Handle>) -> Handle {
                return v.makeString(floatToRoundtrip(static_cast<const FloatVal&>(v.arena().deref(self)).value()));
            },
            std::vector<Handle>{self}));
    return Object::getAttr(vm, self, name);
}
inline std::vector<std::string> FloatVal::inspectMembers() const {
    return {"compare(other, rel_tol = 1e-09, abs_tol = 0.0) -> Bool", "repr() -> String"};
}

// --- SliceVal out-of-line members ------------------------------------------------------------

// What every str() of a handle goes through: the value stays rooted while it prints, since a user `_str_` in it
// may collect, or drop the container's reference to it.
inline std::string stringifyRooted(StringifyCtx& ctx, Handle h) {
    if (!ctx.vm) return ctx.arena.deref(h).str(ctx);
    RootScope rs(*ctx.vm);
    rs.add(h);
    return ctx.arena.deref(h).str(ctx);
}
inline std::string stringifyChild(StringifyCtx& ctx, Handle h) {
    const Object& o = ctx.arena.deref(h);
    if (o.kind() == ValueKind::String) return reprString(static_cast<const StrVal&>(o).value());
    return stringifyRooted(ctx, h);
}
inline std::string KiritoVM::stringify(Handle h) const {
    StringifyCtx ctx{arena_, {}, const_cast<KiritoVM*>(this)};
    return stringifyRooted(ctx, h);
}

inline std::string SliceVal::str(StringifyCtx& ctx) const {
    return stringifyGuarded(this, ctx, "slice(", ")", [&] {
        auto part = [&](Handle h) { return stringifyRooted(ctx, h); };
        return part(start_) + ", " + part(stop_) + ", " + part(step_);
    });
}

inline Handle SliceVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    if (name == "start") return start_;
    if (name == "stop")  return stop_;
    if (name == "step")  return step_;
    // .indices(length) -> [start, stop, step] resolved against `length` (Python slice.indices
    // semantics: None-fill, negative-wrap, clamp; step 0 rejected) — the ergonomic way a user
    // `_getitem_` turns a Slice into concrete bounds. Mirrors the clamping the built-in String/List/
    // Tensor slicers apply.
    if (name == "indices")
        return makeMethod(vm, "indices", {"length"}, [self](KiritoVM& v, std::span<const Handle> a) -> Handle {
            const auto& sl = static_cast<const SliceVal&>(v.arena().deref(self));
            int64_t n = Args(v, a, "slice.indices")[0].asInt("slice.indices length");
            if (n < 0) throw KiritoError("slice.indices: length must be non-negative");
            auto isNone = [&](Handle h) { return v.arena().deref(h).kind() == ValueKind::None; };
            int64_t step = isNone(sl.step_) ? 1 : Value(v, sl.step_).asInt("slice step");
            if (step == 0) throw KiritoError("slice step cannot be zero");
            int64_t lo = step < 0 ? -1 : 0, hi = step < 0 ? n - 1 : n;
            auto bound = [&](Handle h, int64_t dflt) -> int64_t {
                if (isNone(h)) return dflt;
                int64_t x = Value(v, h).asInt("slice bound");
                if (x < 0) x += n;
                return std::clamp<int64_t>(x, lo, hi);
            };
            int64_t start = bound(sl.start_, step < 0 ? hi : lo);
            int64_t stop  = bound(sl.stop_,  step < 0 ? lo : hi);
            RootScope rs(v);   // protect the fresh ints until the List owns them (non-barriered build)
            Handle hs = rs.add(v.makeInt(start)), he = rs.add(v.makeInt(stop)), hp = rs.add(v.makeInt(step));
            auto out = std::make_unique<ListVal>();
            out->elems.push_back(hs);
            out->elems.push_back(he);
            out->elems.push_back(hp);
            return v.alloc(std::move(out));
        }, std::vector<Handle>{self});
    return Object::getAttr(vm, self, name);
}

// --- StrVal out-of-line members --------------------------------------------------------------

inline Handle StrVal::binary(KiritoVM& vm, BinOp op, Handle, Handle rhs) {
    const Object& b = vm.arena().deref(rhs);
    if (op == BinOp::Add) {
        if (b.kind() != ValueKind::String)
            throw KiritoError("can only concatenate String to String, not '" + b.typeName() + "'");
        return vm.makeString(value_ + static_cast<const StrVal&>(b).value());
    }
    if (op == BinOp::Mul) {
        if (b.kind() != ValueKind::Integer)
            throw KiritoError("can only repeat String by an Integer");
        int64_t n = static_cast<const IntVal&>(b).value();
        if (n <= 0 || value_.empty()) return vm.makeString("");
        // Guard against absurd allocations from a dumb/hostile count (e.g. "x" * 10**12): reject up
        // front rather than OOM the host. The product is computed in unsigned to avoid overflow UB.
        if (static_cast<uint64_t>(n) > kMaxRepeat / value_.size())
            throw KiritoError("repeated String too large");
        std::string out;
        out.reserve(value_.size() * static_cast<std::size_t>(n));
        for (int64_t i = 0; i < n; ++i) out += value_;
        return vm.makeString(std::move(out));
    }
    if (b.kind() == ValueKind::String) {
        const std::string& r = static_cast<const StrVal&>(b).value();
        switch (op) {
            case BinOp::Lt: { return vm.makeBool(value_ < r); } break;
            case BinOp::Le: { return vm.makeBool(value_ <= r); } break;
            case BinOp::Gt: { return vm.makeBool(value_ > r); } break;
            case BinOp::Ge: { return vm.makeBool(value_ >= r); } break;
            default: { } break;
        }
    }
    throw KiritoError("type 'String' does not support this operator");
}

// --- Collection out-of-line members ----------------------------------------------------------

// Resolve an Integer key against a sequence length, supporting negative indices (count from the end).
inline std::size_t sequenceIndex(KiritoVM& vm, std::size_t size, Handle key) {
    const Object& k = vm.arena().deref(key);
    if (k.kind() != ValueKind::Integer)
        throw KiritoError("index must be Integer, not '" + k.typeName() + "'");
    int64_t i = static_cast<const IntVal&>(k).value();
    int64_t n = static_cast<int64_t>(size);
    if (i < 0) i += n;
    if (i < 0 || i >= n) throw KiritoError("index out of range");
    return static_cast<std::size_t>(i);
}

inline std::optional<bool> rangeEqualsList(KiritoVM& vm, Handle a, Handle b);

// Value equality that respects a user class's `_eq_` (defined below; forward-declared so the List
// methods above can use it for `index`/`count`/`remove`).
inline bool kiEquals(KiritoVM& vm, Handle a, Handle b);

inline int compareLists(KiritoVM& vm, Handle a, Handle b);
inline bool isListLike(const Object& o) { return o.kind() == ValueKind::List || o.kind() == ValueKind::Array; }

// Ordering for sort()/comparisons: numbers numerically, Strings and Lists lexicographically, else a
// type error. Ordering Lists enables the common multi-key sort idiom (key returns a [k1, k2, ...] list).
inline bool kiLessThan(KiritoVM& vm, Handle a, Handle b) {
    const Object& x = vm.arena().deref(a);
    const Object& y = vm.arena().deref(b);
    // Numbers compare EXACTLY (Integer↔Integer and Integer↔Float both avoid the lossy double round-trip
    // that would collapse int64 magnitudes beyond 2^53 and mis-order sort/sorted/min/max + List compares).
    if (isNumeric(x) && isNumeric(y)) {
        int c = numericCompare(x, y);
        if (c != 2) return c == -1;
        // A NaN operand makes numericCompare "unordered". Returning false both ways would make NaN
        // equivalent to EVERY number (NaN~1, NaN~2 but 1<2) — not a strict weak ordering, so
        // std::sort / min / max are undefined. Impose a total order: NaN sorts as the largest value
        // (after every real, incl. +inf) and NaN is not less than NaN. So x<y iff only y is NaN.
        auto isNan = [](const Object& o) { return o.kind() == ValueKind::Float &&
                                                  static_cast<const FloatVal&>(o).value() != static_cast<const FloatVal&>(o).value(); };
        return isNan(y) && !isNan(x);
    }
    if (x.kind() == ValueKind::String && y.kind() == ValueKind::String)
        return static_cast<const StrVal&>(x).value() < static_cast<const StrVal&>(y).value();
    // Bytes order lexicographically by unsigned byte (as the `< <= > >=` operators already do) — so
    // sorted()/min()/max() work on Bytes too. std::string's `<` is char_traits<char> = unsigned-byte
    // memcmp order, exactly the byte order we want. (Bytes is a NativeClass, so kind() == Instance.)
    if (auto* xb = dynamic_cast<const BytesVal*>(&x))
        if (auto* yb = dynamic_cast<const BytesVal*>(&y))
            return xb->data < yb->data;
    if (isListLike(x) && isListLike(y)) return compareLists(vm, a, b) < 0;
    // Ordering for an Instance-kind value dispatches to its own `<`: a user class via `_lt_`, and a
    // native value type (BigInt, DateTime, …) via its `binary(Lt)` — so sorted()/min()/max() work on
    // them just like the `<` operator does (F07-8: a NativeClass has kind()==Instance but is not an
    // InstanceValue, so it must NOT be gated behind the _lt_ dynamic_cast). A native type that is
    // genuinely unordered (Complex) or non-comparable (Socket) makes its own binary throw clearly.
    if (x.kind() == ValueKind::Instance) {
        const auto* inst = dynamic_cast<const InstanceValue*>(&x);
        if (!inst || inst->findMethod(vm.arena(), "_lt_"))
            return vm.arena().deref(vm.arena().deref(a).binary(vm, BinOp::Lt, a, b)).truthy();
    }
    throw KiritoError("cannot order '" + x.typeName() + "' and '" + y.typeName() + "'");
}

// -1, 0 or 1: the first pair of elements that differs decides, then the length. Nested Lists compare three-way
// as well: asking `<` in both directions at every level would double the work with each one.
inline int compareLists(KiritoVM& vm, Handle a, Handle b) {
    EqualsGuard guard;   // a cyclic or very deep structure would overflow the native stack
    // A user `_lt_` may resize either list, or drop the last reference to a nested one: keep both
    // alive, and re-read the bound and the elements after every comparison.
    RootScope rs(vm);
    rs.add(a);
    rs.add(b);
    const auto& xe = static_cast<const ListVal&>(vm.arena().deref(a)).elems;
    const auto& ye = static_cast<const ListVal&>(vm.arena().deref(b)).elems;
    auto inBoth = [&](std::size_t i) { return i < xe.size() && i < ye.size(); };
    for (std::size_t i = 0; inBoth(i); ++i) {
        if (isListLike(vm.arena().deref(xe[i])) && isListLike(vm.arena().deref(ye[i]))) {
            if (const int order = compareLists(vm, xe[i], ye[i])) return order;
            continue;
        }
        if (kiLessThan(vm, xe[i], ye[i])) return -1;
        if (inBoth(i) && kiLessThan(vm, ye[i], xe[i])) return 1;
    }
    return xe.size() < ye.size() ? -1 : xe.size() > ye.size() ? 1 : 0;
}

// A stable merge sort of `from`, whose items `to` holds as well; the result is in `to`. Not std::stable_sort,
// which requires a consistent `less`: a user `_lt_` need not be one, and the library reads and writes out of
// bounds then. Here every answer is safe and only the order suffers. Sorted input costs n - 1 comparisons.
template <class T, class Less>
inline void mergeSort(std::span<T> from, std::span<T> to, const Less& less) {
    const std::size_t n = from.size(), mid = (n + 1) / 2;
    if (n < 2) return;
    mergeSort(to.first(mid), from.first(mid), less);
    mergeSort(to.subspan(mid), from.subspan(mid), less);
    std::size_t left = 0, right = mid, out = 0;
    if (less(from[mid], from[mid - 1]))
        while (left < mid && right < n) to[out++] = less(from[right], from[left]) ? from[right++] : from[left++];
    while (left < mid) to[out++] = from[left++];
    while (right < n) to[out++] = from[right++];
}

// The one stable sort behind sorted(), List.sort and a lowered `sorted(xs, key = <lambda>)`: the items in
// the order of their precomputed keys (so a key function runs once per item). Precondition: both spans
// stay valid and GC-rooted throughout — a user `_lt_` runs arbitrary code.
inline std::vector<Handle> sortByKeys(KiritoVM& vm, std::span<const Handle> items, std::span<const Handle> keys,
                                      bool reverse) {
    std::vector<std::pair<Handle, Handle>> tagged;  // (key, item)
    tagged.reserve(items.size());
    for (std::size_t i = 0; i < items.size(); ++i) tagged.emplace_back(keys[i], items[i]);
    auto scratch = tagged;
    mergeSort(std::span(scratch), std::span(tagged), [&](const auto& x, const auto& y) {
        return reverse ? kiLessThan(vm, y.first, x.first) : kiLessThan(vm, x.first, y.first);
    });
    std::vector<Handle> sorted;
    sorted.reserve(tagged.size());
    for (const auto& [key, item] : tagged) sorted.push_back(item);
    return sorted;
}

// Does an element with `key` replace the current best of min()/max()? Strictly better only: the first of
// several equal elements wins.
inline bool extremumReplaces(KiritoVM& vm, Handle bestKey, Handle key, bool wantMax) {
    return wantMax ? kiLessThan(vm, bestKey, key) : kiLessThan(vm, key, bestKey);
}
inline std::string emptyExtremumError(bool wantMax) {
    return std::string(wantMax ? "max" : "min") + "() arg is an empty sequence";
}

inline Handle ListVal::getItem(KiritoVM& vm, std::span<const Handle> keys) {
    Handle k = singleKey(*this, keys);
    if (const auto sliced = sliceByValue(vm, *this, k)) return *sliced;
    return elems[sequenceIndex(vm, elems.size(), k)];
}
inline void ListVal::setItem(KiritoVM& vm, std::span<const Handle> keys, Handle value) {
    Handle k = singleKey(*this, keys);
    const Object& ko = vm.arena().deref(k);
    if (ko.kind() == ValueKind::Slice) {   // Python list slice-assignment `lst[a:b:c] = iterable`
        const auto& sv = static_cast<const SliceVal&>(ko);
        std::vector<Handle> repl;   // RHS elements; nothing allocates before this List holds them
        for (const Value& e : Value(vm, value).items()) repl.push_back(e.handle());
        // Only now: a user iterator may have resized this very List.
        const tns::SliceRange r = tns::resolveSlice(vm, sv.startH(), sv.stopH(), sv.stepH(), elems.size());
        if (r.step == 1) {
            const std::size_t stop = static_cast<std::size_t>(std::max(r.start, r.stop));   // start past stop: insert at start
            // contiguous splice (may resize). Rebuild through the barriered clear+append (no alloc
            // between capturing `result` and re-appending, so the captured handles stay live).
            std::vector<Handle> result;
            result.reserve(static_cast<std::size_t>(r.start) + repl.size() + (elems.size() - stop));
            for (int64_t i = 0; i < r.start; ++i) result.push_back(elems[static_cast<std::size_t>(i)]);
            for (Handle h : repl) result.push_back(h);
            for (std::size_t i = stop; i < elems.size(); ++i) result.push_back(elems[i]);
            clearElems();
            for (Handle h : result) append(vm.arena(), h);
        } else {
            // extended slice: element counts must match; assign in place. Count is computed
            // overflow-safely (a near-INT64 step must not be walked via `i += step`); each concrete
            // index r.start + j*r.step then stays within the clamped range, so it can't overflow.
            int64_t count = tns::rangeCount(r.start, r.stop, r.step);
            if (static_cast<std::size_t>(count) != repl.size())
                throw KiritoError("list slice assignment size mismatch: " + std::to_string(count) +
                                  " target(s) but " + std::to_string(repl.size()) + " value(s)");
            for (int64_t j = 0; j < count; ++j)
                setElem(vm.arena(), static_cast<std::size_t>(r.start + j * r.step), repl[static_cast<std::size_t>(j)]);
        }
        return;
    }
    setElem(vm.arena(), sequenceIndex(vm, elems.size(), k), value);
}
inline Handle ListVal::binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) {
    const Object& b = vm.arena().deref(rhs);
    // `+` concatenates two Lists into a new List.
    if (op == BinOp::Add) {
        if (b.kind() != ValueKind::List && b.kind() != ValueKind::Array)
            throw KiritoError("can only concatenate List to List, not '" + b.typeName() + "'");
        RootScope rs(vm);
        auto out = std::make_unique<ListVal>();
        out->elems = elems;
        const auto& be = static_cast<const ListVal&>(b).elems;
        out->elems.insert(out->elems.end(), be.begin(), be.end());
        return vm.alloc(std::move(out));
    }
    // `*` repeats a List by an Integer count (element handles are shared, so
    // `[[0]] * 3` is three references to the same inner list). Guarded against absurd counts.
    if (op == BinOp::Mul) {
        if (b.kind() != ValueKind::Integer)
            throw KiritoError("can only repeat List by an Integer");
        int64_t n = static_cast<const IntVal&>(b).value();
        RootScope rs(vm);
        auto out = std::make_unique<ListVal>();
        if (n > 0 && !elems.empty()) {
            if (static_cast<uint64_t>(n) > kMaxRepeat / elems.size())
                throw KiritoError("repeated List too large");
            out->elems.reserve(elems.size() * static_cast<std::size_t>(n));
            for (int64_t i = 0; i < n; ++i)
                out->elems.insert(out->elems.end(), elems.begin(), elems.end());
        }
        return vm.alloc(std::move(out));
    }
    // Ordering: lexicographic, element-by-element (compareLists), only against another List.
    if (op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge) {
        if (b.kind() != ValueKind::List && b.kind() != ValueKind::Array)
            throw KiritoError("cannot order 'List' and '" + b.typeName() + "'");
        const int order = compareLists(vm, self, rhs);
        switch (op) {
            case BinOp::Lt: { return vm.makeBool(order < 0); } break;
            case BinOp::Le: { return vm.makeBool(order <= 0); } break;
            case BinOp::Gt: { return vm.makeBool(order > 0); } break;
            case BinOp::Ge: { return vm.makeBool(order >= 0); } break;
            default: { } break;
        }
    }
    return Object::binary(vm, op, self, rhs);
}

inline Handle ListVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    if (name == "append")
        return makeMethod(vm, "append", {"item"},
            [self](KiritoVM& vm, std::span<const Handle> args) -> Handle {
                if (args.size() != 1) throw KiritoError("append expected 1 argument");
                static_cast<ListVal&>(vm.arena().deref(self)).append(vm.arena(), args[0]);
                return vm.none();
            },
            std::vector<Handle>{self});
    if (name == "pop")
        return makeMethod(vm, "pop", {"index"},
            [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                auto& list = static_cast<ListVal&>(vm.arena().deref(self));
                if (list.elems.empty()) throw KiritoError("pop from empty List");
                // pop() removes the last element; pop(i) removes (and returns) index i (negative
                // counts from the end).
                int64_t idx = static_cast<int64_t>(list.elems.size()) - 1;
                if (!a.empty()) {
                    const Object& o = vm.arena().deref(a[0]);
                    if (o.kind() != ValueKind::Integer) throw KiritoError("pop index must be an Integer");
                    idx = static_cast<const IntVal&>(o).value();
                    if (idx < 0) idx += static_cast<int64_t>(list.elems.size());
                    if (idx < 0 || idx >= static_cast<int64_t>(list.elems.size()))
                        throw KiritoError("pop index out of range");
                }
                Handle v = list.elems[static_cast<std::size_t>(idx)];
                const bool atEnd = idx + 1 == static_cast<int64_t>(list.elems.size());
                list.elems.erase(list.elems.begin() + static_cast<std::ptrdiff_t>(idx));
                if (!atEnd) list.gcReorderShift();   // erase-mid shifts later elements off their cards
                return v;
            },
            std::vector<Handle>{self});
    auto self_list = [](KiritoVM& vm, Handle self) -> ListVal& {
        return static_cast<ListVal&>(vm.arena().deref(self));
    };
    // apply(fn) — a new List with `fn` applied to each element (like tensor.apply: same type out).
    if (name == "apply")
        return makeMethod(vm, "apply", {"fn"}, [self, self_list](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("apply expects a function");
            Handle fn = a[0];
            std::vector<Handle> src = self_list(vm, self).elems;   // snapshot: fn must not see the result
            RootScope rs(vm);
            rs.addAll(src);   // fn may clear THIS list + allocate; keep the snapshot elements alive
            auto out = std::make_unique<ListVal>();
            out->elems.reserve(src.size());
            for (Handle h : src) {
                std::array<Handle, 1> args{h};
                out->elems.push_back(rs.add(vm.arena().deref(fn).call(vm, args)));
            }
            return vm.alloc(std::move(out));
        }, std::vector<Handle>{self});
    if (name == "reverse")
        return makeMethod(vm,
            "reverse", {}, [self, self_list](KiritoVM& vm, std::span<const Handle>) -> Handle {
                auto& l = self_list(vm, self);
                std::reverse(l.elems.begin(), l.elems.end());
                l.gcReorderShift();   // every element moved to a new index -> cards stale
                return vm.none();
            }, std::vector<Handle>{self});
    if (name == "sort")
        return makeMethod(vm,
            "sort", {"key", "reverse"}, [self, self_list](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                // sort([key][, reverse]) — STABLE in-place sort. `key` is an optional callable
                // mapping each element to a sort key; `reverse` (a truthy 2nd arg) descends.
                Handle keyFn{};
                bool hasKey = false, reverse = false;
                if (!a.empty() && vm.arena().deref(a[0]).kind() != ValueKind::None) {
                    keyFn = a[0];
                    hasKey = true;
                }
                if (a.size() > 1) reverse = vm.arena().deref(a[1]).truthy();
                // Snapshot the elements first: the `key` fn and the `_lt_` comparator run arbitrary
                // Kirito code that may mutate THIS list (append/clear), which would realloc `elems`
                // and dangle a cached reference/iterator (a UAF). We sort the snapshot and write the
                // result back once all user code has run, unless that code changed the List: the
                // result would undo the change, so the List keeps it and sort() throws.
                std::vector<Handle> src = self_list(vm, self).elems;
                RootScope rs(vm);
                rs.addAll(src);   // key/_lt_ may clear THIS list + allocate; keep the snapshot alive
                std::vector<Handle> keys;
                if (hasKey)
                    for (Handle el : src) {
                        std::array<Handle, 1> args{el};
                        keys.push_back(rs.add(vm.arena().deref(keyFn).call(vm, args)));
                    }
                std::vector<Handle> ordered = sortByKeys(vm, src, hasKey ? keys : src, reverse);
                auto& l = self_list(vm, self);
                if (l.elems != src) throw KiritoError("sort: the List was changed while it was being sorted");
                l.elems = std::move(ordered);
                l.gcReorderShift();   // rewritten order -> existing young children moved off their cards
                return vm.none();
            }, std::vector<Handle>{self});
    if (name == "insert")
        // minArgs=2: a keyword call skipping a required slot (insert(item=99)) throws
        // "missing required argument 'index'" rather than None-filling it into a misleading
        // "insert expects an Integer" downstream (A05-2).
        return makeMethod(vm,
            "insert", {"index", "item"}, [self, self_list](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.size() < 2) throw KiritoError("insert expects (index, item)");
                auto& list = self_list(vm, self);
                int64_t i = argInt(vm, a[0], "insert");  // checked: a non-Integer index is a clean error, not a bad downcast
                if (i < 0) i += static_cast<int64_t>(list.elems.size());
                if (i < 0) i = 0;
                if (i > static_cast<int64_t>(list.elems.size())) i = static_cast<int64_t>(list.elems.size());
                list.insertElem(vm.arena(), static_cast<std::size_t>(i), a[1]);
                return vm.none();
            }, std::vector<Handle>{self}, 2);
    if (name == "remove")
        return makeMethod(vm,
            "remove", {"value"}, [self, self_list](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.empty()) throw KiritoError("remove expects a value");
                // Find in a GC-rooted snapshot: kiEquals may run a user _eq_ that reallocs/mutates this
                // List, dangling a live `elems` reference (A09-1). Then erase that element, wherever it is
                // in the LIVE list by now.
                RootScope rs(vm);
                std::vector<Handle> snap = self_list(vm, self).elems;
                for (Handle h : snap) rs.add(h);
                for (Handle h : snap)
                    if (kiEquals(vm, h, a[0])) {
                        auto& l = self_list(vm, self);
                        const auto found = std::find(l.elems.begin(), l.elems.end(), h);
                        if (found == l.elems.end()) break;
                        l.elems.erase(found);
                        l.gcReorderShift();
                        return vm.none();
                    }
                throw KiritoError("remove: value not in List");
            }, std::vector<Handle>{self});
    if (name == "index")
        return makeMethod(vm,
            "index", {"value", "start", "end"}, [self, self_list](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.empty()) throw KiritoError("index expects a value");
                RootScope rs(vm);                                    // search a rooted snapshot (A09-1)
                std::vector<Handle> snap = self_list(vm, self).elems;
                for (Handle h : snap) rs.add(h);
                // Optional [start[, end]] search window (negatives count from the end).
                int64_t n = static_cast<int64_t>(snap.size()), start = 0, end = n;
                auto clampIdx = [&](Handle h, int64_t dflt) {
                    if (vm.arena().deref(h).kind() == ValueKind::None) return dflt;
                    int64_t k = argInt(vm, h, "index");
                    if (k < 0) k += n;
                    return k < 0 ? int64_t{0} : k > n ? n : k;
                };
                if (a.size() > 1) start = clampIdx(a[1], 0);
                if (a.size() > 2) end = clampIdx(a[2], n);
                for (int64_t i = start; i < end; ++i)
                    if (kiEquals(vm, snap[static_cast<std::size_t>(i)], a[0]))
                        return vm.makeInt(i);
                throw KiritoError("index: value not in List");
            }, std::vector<Handle>{self});
    if (name == "extend")
        return makeMethod(vm,
            "extend", {"iterable"}, [self, self_list](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.empty()) throw KiritoError("extend expects an iterable");
                streamIterate(vm, a[0], "extend expects an iterable", [&](Handle h) {  // streams a lazy source
                    self_list(vm, self).append(vm.arena(), h);   // re-deref each step: append can't move it (non-moving arena)
                    return true;
                });
                return vm.none();
            }, std::vector<Handle>{self});
    if (name == "copy")
        return makeMethod(vm,
            "copy", {}, [self, self_list](KiritoVM& vm, std::span<const Handle>) -> Handle {
                // Shallow copy: a new List sharing the same element handles (aliasing preserved).
                auto c = std::make_unique<ListVal>();
                c->elems = self_list(vm, self).elems;
                return vm.alloc(std::move(c));
            }, std::vector<Handle>{self});
    if (name == "clear")
        return makeMethod(vm,
            "clear", {}, [self, self_list](KiritoVM& vm, std::span<const Handle>) -> Handle {
                self_list(vm, self).clearElems();   // resets elems + cards (single-sourced)
                return vm.none();
            }, std::vector<Handle>{self});
    if (name == "count")
        return makeMethod(vm,
            "count", {"value"}, [self, self_list](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.size() != 1) throw KiritoError("count expected 1 argument");
                RootScope rs(vm);                                    // count over a rooted snapshot (A09-1)
                std::vector<Handle> snap = self_list(vm, self).elems;
                for (Handle h : snap) rs.add(h);
                int64_t n = 0;
                for (Handle h : snap)
                    if (kiEquals(vm, h, a[0])) ++n;
                return vm.makeInt(n);
            }, std::vector<Handle>{self});
    return Object::getAttr(vm, self, name);
}

inline Handle DictVal::getItem(KiritoVM& vm, std::span<const Handle> keys) {
    Handle key = singleKey(*this, keys);
    const Handle* v = find(vm.arena(), key);
    if (!v) throw KiritoError("key not found: " + vm.stringify(key));
    return *v;
}
inline void DictVal::setItem(KiritoVM& vm, std::span<const Handle> keys, Handle value) {
    Handle key = singleKey(*this, keys);
    set(vm.arena(), key, value);
}
// A new Dict with the same entries in the same order: d.copy() and Dict(d).
inline Handle copyDict(KiritoVM& vm, const DictVal& d) {
    auto c = std::make_unique<DictVal>();
    c->entries = d.entries; c->index = d.index; c->count = d.count; c->tombstones = d.tombstones;
    return vm.alloc(std::move(c));   // fresh (young) copy -> no cards to carry
}

inline Handle DictVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    auto bind = [&](const char* nm, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self});
    };
    // Like bind but with `req` leading REQUIRED params: a keyword call that skips one (e.g.
    // d.setdefault(default=7)) errors instead of silently passing None as the key (A05-2).
    auto bindReq = [&](const char* nm, std::size_t req, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self}, req);
    };
    auto dict = [](KiritoVM& vm, Handle self) -> DictVal& {
        return static_cast<DictVal&>(vm.arena().deref(self));
    };
    // apply(fn) — a new Dict with the same keys and `fn` applied to each value (like tensor.apply).
    if (name == "apply")
        return bind("apply", {"fn"}, [self, dict](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("apply expects a function");
            Handle fn = a[0];
            auto pairs = dict(vm, self).pairs();                  // snapshot
            RootScope rs(vm);
            for (auto& [k, v] : pairs) { rs.add(k); rs.add(v); }  // fn may clear THIS dict + allocate
            auto out = std::make_unique<DictVal>();
            for (auto& [k, v] : pairs) {
                std::array<Handle, 1> args{v};
                Handle nv = rs.add(vm.arena().deref(fn).call(vm, args));
                out->set(vm.arena(), k, nv);
            }
            return vm.alloc(std::move(out));
        });
    if (name == "keys")
        return bind("keys", {}, [self, dict](KiritoVM& vm, std::span<const Handle>) -> Handle {
            RootScope rs(vm);
            auto list = std::make_unique<ListVal>();
            for (Handle k : dict(vm, self).keys()) list->elems.push_back(rs.add(k));
            return vm.alloc(std::move(list));
        });
    if (name == "values")
        return bind("values", {}, [self, dict](KiritoVM& vm, std::span<const Handle>) -> Handle {
            RootScope rs(vm);
            auto list = std::make_unique<ListVal>();
            for (const auto& [k, v] : dict(vm, self).pairs()) list->elems.push_back(rs.add(v));
            return vm.alloc(std::move(list));
        });
    if (name == "items")
        return bind("items", {}, [self, dict](KiritoVM& vm, std::span<const Handle>) -> Handle {
            RootScope rs(vm);
            auto list = std::make_unique<ListVal>();
            for (const auto& [k, v] : dict(vm, self).pairs()) {   // pairs(): one walk, no per-key re-probe
                auto pair = std::make_unique<ListVal>();
                pair->elems.push_back(k);
                pair->elems.push_back(v);
                list->elems.push_back(rs.add(vm.alloc(std::move(pair))));
            }
            return vm.alloc(std::move(list));
        });
    if (name == "get")
        return bindReq("get", 1, {"key", "default"}, [self, dict](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("get expects a key");
            const Handle* v = dict(vm, self).find(vm.arena(), a[0]);
            if (v) return *v;
            return a.size() > 1 ? a[1] : vm.none();
        });
    if (name == "pop")
        return bindReq("pop", 1, {"key", "default"}, [self, dict](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("pop expects a key");
            if (const auto value = dict(vm, self).take(vm.arena(), a[0])) return *value;
            if (a.size() > 1) return a[1];
            throw KiritoError("pop: key not found");
        });
    if (name == "remove")
        return bind("remove", {"key"}, [self, dict](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("remove expects a key");
            // Like pop, throw on a missing key (the doc says "throws if absent; like pop but
            // returns nothing"). DictVal::remove returns a bool telling whether anything was deleted.
            if (!dict(vm, self).remove(vm.arena(), a[0]))
                throw KiritoError("key not found: " + vm.stringify(a[0]));
            return vm.none();
        });
    if (name == "copy")
        return bind("copy", {}, [self, dict](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return copyDict(vm, dict(vm, self));
        });
    if (name == "clear")
        return bind("clear", {}, [self, dict](KiritoVM& vm, std::span<const Handle>) -> Handle {
            dict(vm, self).clear();  // guarded: rejects a reentrant clear mid-probe (double-free)
            return vm.none();
        });
    if (name == "update")
        return bind("update", {"other"}, [self, dict](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // update(other): merge another Dict, or an iterable of [key, value] pairs (entries override).
            if (a.size() != 1) throw KiritoError("update expected 1 argument");
            Object& o = vm.arena().deref(a[0]);
            // Root every level: DictVal::set runs a user _hash_/_eq_, which may allocate and empty `other`,
            // and a user _iter_ may hand back a freshly built container that nothing else roots.
            RootScope rs(vm);
            if (o.kind() == ValueKind::Dict) {
                const auto pairs = static_cast<const DictVal&>(o).pairs();
                for (const auto& [k, v] : pairs) { rs.add(k); rs.add(v); }
                for (const auto& [k, v] : pairs) dict(vm, self).set(vm.arena(), k, v);
                return vm.none();
            }
            auto pairs = rootedIterate(vm, a[0], rs, "update expects a Dict or an iterable of [key, value] pairs");
            for (Handle pairH : pairs) {
                auto pit = rootedIterate(vm, pairH, rs, "update: each pair must have exactly 2 elements (key, value)");
                if (pit.size() != 2)
                    throw KiritoError("update: each pair must have exactly 2 elements (key, value)");
                dict(vm, self).set(vm.arena(), pit[0], pit[1]);
            }
            return vm.none();
        });
    if (name == "setdefault")
        return bindReq("setdefault", 1, {"key", "default"}, [self, dict](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // setdefault(key[, default]): return existing value, else insert default (or None).
            if (a.empty()) throw KiritoError("setdefault expected at least 1 argument");
            auto& d = dict(vm, self);
            const Handle* v = d.find(vm.arena(), a[0]);
            if (v) return *v;
            Handle dflt = a.size() > 1 ? a[1] : vm.none();
            d.set(vm.arena(), a[0], dflt);
            return dflt;
        });
    if (name == "popitem")
        return bind("popitem", {}, [self, dict](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto& d = dict(vm, self);
            RootScope rs(vm);
            auto kv = d.popArbitrary();   // takes the pair from its bucket; see the comment there
            Handle k = rs.add(kv.first);  // (a NaN key can't be looked back up, and this drains it)
            Handle v = rs.add(kv.second);
            auto pair = std::make_unique<ListVal>();
            pair->elems.push_back(k);
            pair->elems.push_back(v);
            return vm.alloc(std::move(pair));
        });
    return Object::getAttr(vm, self, name);
}

inline Handle SetVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    // apply(fn) — a new Set with `fn` applied to each element (like tensor.apply: same type out;
    // transformed elements that collide collapse, as in any Set).
    if (name == "apply")
        return makeMethod(vm, "apply", {"fn"}, [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("apply expects a function");
            Handle fn = a[0];
            std::vector<Handle> src = static_cast<SetVal&>(vm.arena().deref(self)).items();  // snapshot
            RootScope rs(vm);
            rs.addAll(src);   // fn may clear THIS set + allocate; keep the snapshot elements alive
            auto out = std::make_unique<SetVal>();
            for (Handle h : src) {
                std::array<Handle, 1> args{h};
                out->add(vm.arena(), rs.add(vm.arena().deref(fn).call(vm, args)));
            }
            return vm.alloc(std::move(out));
        }, std::vector<Handle>{self});
    if (name == "add")
        return makeMethod(vm, "add", {"value"},
            [self](KiritoVM& vm, std::span<const Handle> args) -> Handle {
                if (args.size() != 1) throw KiritoError("add expected 1 argument");
                static_cast<SetVal&>(vm.arena().deref(self)).add(vm.arena(), args[0]);
                return vm.none();
            },
            std::vector<Handle>{self});
    if (name == "contains")
        return makeMethod(vm, "contains", {"value"},
            [self](KiritoVM& vm, std::span<const Handle> args) -> Handle {
                if (args.size() != 1) throw KiritoError("contains expected 1 argument");
                return vm.makeBool(static_cast<SetVal&>(vm.arena().deref(self)).contains(vm.arena(), args[0]));
            },
            std::vector<Handle>{self});
    auto set_of = [](KiritoVM& vm, Handle h) -> SetVal& { return static_cast<SetVal&>(vm.arena().deref(h)); };
    auto bind = [&](const char* nm, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self});
    };
    if (name == "remove")
        return bind("remove", {"value"}, [self, set_of](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("remove expects a value");
            auto& s = set_of(vm, self);
            const Object& v = vm.arena().deref(a[0]);
            if (!v.hashable()) throw unhashableError(v.typeName());  // canonical
                // message (matches Set.add / Dict / hash()) — before the not-found path below.
            if (!s.remove(vm.arena(), a[0])) throw KiritoError("remove: value not in Set");
            return vm.none();
        });
    if (name == "copy")
        return bind("copy", {}, [self, set_of](KiritoVM& vm, std::span<const Handle>) -> Handle {
            auto c = std::make_unique<SetVal>();
            auto& s = set_of(vm, self);
            c->entries = s.entries; c->index = s.index; c->count = s.count; c->tombstones = s.tombstones;
            return vm.alloc(std::move(c));   // fresh (young) copy -> no cards to carry
        });
    if (name == "discard")  // remove if present, no error if absent (cf. remove); an unhashable value
        return bind("discard", {"value"}, [self, set_of](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError("discard expects a value");
            auto& s = set_of(vm, self);
            s.remove(vm.arena(), a[0]);   // still throws on an unhashable value (as Dict/Set do); the
            return vm.none();             // return value (present-or-not) is ignored — silent only on absence
        });
    if (name == "clear")
        return bind("clear", {}, [self, set_of](KiritoVM& vm, std::span<const Handle>) -> Handle {
            set_of(vm, self).clear();  // guarded: rejects a reentrant clear mid-probe (double-free)
            return vm.none();
        });
    if (name == "pop")  // remove and return an arbitrary element
        return bind("pop", {}, [self, set_of](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return set_of(vm, self).popArbitrary();  // guarded like clear()
        });
    if (name == "union" || name == "intersection" || name == "difference" ||
        name == "symmetricdifference") {
        std::string op(name);
        return bind(op.c_str(), {"other"}, [self, set_of, op](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError(op + " expects an iterable");
            RootScope rs(vm);
            auto result = std::make_unique<SetVal>();
            auto& s = set_of(vm, self);
            auto other = vm.arena().deref(a[0]).iterate(vm);
            if (!other) throw KiritoError(op + " expects an iterable");
            // GC-root the elements of both sides for the whole operation: iterating a String/Bytes/range
            // yields FRESHLY allocated handles reachable from no root, and a user _hash_/_eq_ may empty
            // either Set while `result` is not in the arena yet.
            const std::vector<Handle> mine = s.items();
            rs.addAll(mine);
            rs.addAll(*other);
            if (op == "union") {
                for (Handle e : mine) result->add(vm.arena(), e);
                for (Handle e : *other) result->add(vm.arena(), e);
            } else if (op == "intersection") {
                SetVal otherSet;
                for (Handle e : *other) otherSet.add(vm.arena(), e);
                for (Handle e : mine) if (otherSet.contains(vm.arena(), e)) result->add(vm.arena(), e);
            } else if (op == "difference") {
                SetVal otherSet;
                for (Handle e : *other) otherSet.add(vm.arena(), e);
                for (Handle e : mine) if (!otherSet.contains(vm.arena(), e)) result->add(vm.arena(), e);
            } else {  // symmetricdifference: in one but not both
                SetVal otherSet;
                for (Handle e : *other) otherSet.add(vm.arena(), e);
                for (Handle e : mine) if (!otherSet.contains(vm.arena(), e)) result->add(vm.arena(), e);
                for (Handle e : otherSet.items()) if (!s.contains(vm.arena(), e)) result->add(vm.arena(), e);
            }
            return vm.alloc(std::move(result));
        });
    }
    if (name == "issubset" || name == "issuperset" || name == "isdisjoint") {
        std::string op(name);
        return bind(op.c_str(), {"other"}, [self, set_of, op](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (a.empty()) throw KiritoError(op + " expects an iterable");
            auto& s = set_of(vm, self);
            auto other = vm.arena().deref(a[0]).iterate(vm);
            if (!other) throw KiritoError(op + " expects an iterable");
            // Root the elements of both sides, as the union family does (A08-5). `otherSet` is a stack
            // local invisible to the GC, so its elements live in `rs` too.
            RootScope rs(vm);
            const std::vector<Handle> mine = s.items();
            rs.addAll(mine);
            rs.addAll(*other);
            SetVal otherSet;
            for (Handle e : *other) otherSet.add(vm.arena(), e);
            if (op == "issubset") {
                for (Handle e : mine) if (!otherSet.contains(vm.arena(), e)) return vm.makeBool(false);
                return vm.makeBool(true);
            }
            if (op == "issuperset") {
                for (Handle e : otherSet.items()) if (!s.contains(vm.arena(), e)) return vm.makeBool(false);
                return vm.makeBool(true);
            }
            for (Handle e : mine) if (otherSet.contains(vm.arena(), e)) return vm.makeBool(false);  // isdisjoint
            return vm.makeBool(true);
        });
    }
    return Object::getAttr(vm, self, name);
}

// Set algebra via operators. Kirito has no |/&/^ tokens, so the natural operators are `-` (difference)
// and the ordering comparisons as (proper) subset/superset. All require a Set on
// the right; anything else defers to the base (a clear "unsupported operator" error). union/
// intersection/symmetricdifference stay as methods; ==/!= go through equals().
inline Handle SetVal::binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) {
    const Object& ro = vm.arena().deref(rhs);
    if (ro.kind() != ValueKind::Set) return Object::binary(vm, op, self, rhs);
    const SetVal& a = static_cast<const SetVal&>(vm.arena().deref(self));
    const SetVal& b = static_cast<const SetVal&>(ro);
    // Every walk below is over a rooted snapshot: a user _hash_/_eq_ may empty the Set it came from.
    auto subset = [&](const SetVal& x, const SetVal& y) {        // x is a subset of y
        RootScope rs(vm);
        const std::vector<Handle> items = x.items();
        rs.addAll(items);
        for (Handle e : items) if (!y.contains(vm.arena(), e)) return false;
        return true;
    };
    switch (op) {
        case BinOp::Sub: {                                      // difference: in a, not in b
            RootScope rs(vm);
            auto r = std::make_unique<SetVal>();
            const std::vector<Handle> items = a.items();
            rs.addAll(items);
            for (Handle e : items) if (!b.contains(vm.arena(), e)) r->add(vm.arena(), e);
            return vm.alloc(std::move(r));
        } break;
        case BinOp::Le: { return vm.makeBool(subset(a, b)); } break;                          // a <= b
        case BinOp::Ge: { return vm.makeBool(subset(b, a)); } break;                          // a >= b
        case BinOp::Lt: { return vm.makeBool(a.count < b.count && subset(a, b)); } break;     // a < b (proper)
        case BinOp::Gt: { return vm.makeBool(b.count < a.count && subset(b, a)); } break;     // a > b (proper)
        default: { return Object::binary(vm, op, self, rhs); } break;
    }
}

// --- slicing helper --------------------------------------------------------------------------

// --- String indexing / slicing / iteration (UTF-8 aware) -------------------------------------

inline Handle StrVal::getItem(KiritoVM& vm, std::span<const Handle> keys) {
    if (const auto sliced = sliceByValue(vm, *this, singleKey(*this, keys))) return *sliced;
    if (isAscii()) {  // O(1): code-point index == byte index
        std::size_t i = sequenceIndex(vm, value_.size(), singleKey(*this, keys));
        return vm.makeString(value_.substr(i, 1));
    }
    const auto& starts = codePointStarts();  // cached
    std::size_t i = sequenceIndex(vm, starts.size(), singleKey(*this, keys));
    std::size_t b = starts[i];
    std::size_t e = (i + 1 < starts.size()) ? starts[i + 1] : value_.size();
    return vm.makeString(value_.substr(b, e - b));
}

inline Handle StrVal::slice(KiritoVM& vm, Handle s, Handle e, Handle st) {
    if (isAscii()) {  // byte slice == code-point slice
        int64_t len = static_cast<int64_t>(value_.size());
        std::string out;
        for (int64_t i : sliceIndices(vm, len, s, e, st)) out += value_[static_cast<std::size_t>(i)];
        return vm.makeString(std::move(out));
    }
    const auto& starts = codePointStarts();
    int64_t len = static_cast<int64_t>(starts.size());
    std::string out;
    for (int64_t i : sliceIndices(vm, len, s, e, st)) {
        const std::size_t at = static_cast<std::size_t>(i);
        std::size_t b = starts[at];
        std::size_t en = (i + 1 < len) ? starts[at + 1] : value_.size();
        out.append(value_, b, en - b);
    }
    return vm.makeString(std::move(out));
}

inline std::optional<std::vector<Handle>> StrVal::iterate(KiritoVM& vm) {
    RootScope rs(vm);  // each character is a fresh String; protect them while building
    std::vector<Handle> out;
    if (isAscii()) {
        out.reserve(value_.size());
        for (char c : value_) out.push_back(rs.add(vm.makeString(std::string(1, c))));
        return out;
    }
    const auto& starts = codePointStarts();
    out.reserve(starts.size());
    for (std::size_t i = 0; i < starts.size(); ++i) {
        std::size_t b = starts[i];
        std::size_t e = (i + 1 < starts.size()) ? starts[i + 1] : value_.size();
        out.push_back(rs.add(vm.makeString(value_.substr(b, e - b))));
    }
    return out;
}

inline bool StrVal::contains(KiritoVM& vm, Handle value) {
    const Object& o = vm.arena().deref(value);
    if (o.kind() != ValueKind::String)
        throw KiritoError("'in <String>' requires a String, not '" + o.typeName() + "'");
    return value_.find(static_cast<const StrVal&>(o).value()) != std::string::npos;
}

// Read a String argument or throw.
inline const std::string& asStr(KiritoVM& vm, Handle h, const char* what) {
    const Object& o = vm.arena().deref(h);
    if (o.kind() != ValueKind::String) throw KiritoError(std::string(what) + " requires a String");
    return static_cast<const StrVal&>(o).value();
}

// Map a code-point index (negative counts from the end, out-of-range clamps) to a byte offset and
// back, for the positions of the search methods. Both use the String's cached offsets, so that a loop
// of `find(sub, start)` over one long String does not scan it on every call.
inline std::size_t cpIndexToByte(const StrVal& s, int64_t cp) {
    const std::size_t count = s.isAscii() ? s.value().size() : s.codePointStarts().size();
    if (cp < 0) cp = std::max<int64_t>(cp + static_cast<int64_t>(count), 0);
    if (static_cast<uint64_t>(cp) >= count) return s.value().size();
    const std::size_t i = static_cast<std::size_t>(cp);
    return s.isAscii() ? i : s.codePointStarts()[i];
}
inline int64_t byteToCpIndex(const StrVal& s, std::size_t byte) {
    if (s.isAscii()) return static_cast<int64_t>(byte);
    const auto& starts = s.codePointStarts();
    return std::lower_bound(starts.begin(), starts.end(), byte) - starts.begin();
}

// Decode a UTF-8 string to its code points (so edit distance is by character, not byte).
inline std::vector<uint32_t> strCodepoints(const std::string& s) {
    std::vector<uint32_t> cps;
    for (std::size_t st : utf8Starts(s)) cps.push_back(utf8DecodeAt(s, st));
    return cps;
}

// Levenshtein (edit) distance between two code-point sequences — the classic O(m·n) dynamic
// program with two rolling rows (O(min(m,n)) memory). Insert/delete/substitute each cost 1.
inline int64_t levenshteinDistance(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    if (a.empty()) return static_cast<int64_t>(b.size());
    if (b.empty()) return static_cast<int64_t>(a.size());
    // Iterate over the longer string's columns with the shorter along the rows to bound memory.
    const std::vector<uint32_t>& s = a.size() <= b.size() ? a : b;
    const std::vector<uint32_t>& t = a.size() <= b.size() ? b : a;
    std::size_t m = s.size(), n = t.size();
    std::vector<int64_t> prev(m + 1), cur(m + 1);
    for (std::size_t i = 0; i <= m; ++i) prev[i] = static_cast<int64_t>(i);
    for (std::size_t j = 1; j <= n; ++j) {
        cur[0] = static_cast<int64_t>(j);
        for (std::size_t i = 1; i <= m; ++i) {
            int64_t cost = (s[i - 1] == t[j - 1]) ? 0 : 1;
            cur[i] = std::min({prev[i] + 1, cur[i - 1] + 1, prev[i - 1] + cost});
        }
        std::swap(prev, cur);
    }
    return prev[m];
}

inline Handle StrVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    auto bind = [&](const char* nm, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self});
    };
    // Like `bind`, but enforces a minimum positional arity before the impl runs. makeMethod's
    // positional fast path forwards the call args verbatim, so a method that dereferences a[0]/a[1]
    // would read past an empty span on an under-arity call (UB / nondeterministic). Methods with a
    // required leading argument use this so a missing arg is a clean, deterministic error.
    auto bindReq = [&](std::string nm, std::size_t minArgs, std::vector<std::string> params, NativeFn fn) {
        NativeFn guarded = [nm, minArgs, fn](KiritoVM& v, std::span<const Handle> a) -> Handle {
            if (a.size() < minArgs)
                throw KiritoError(nm + "() expected at least " + std::to_string(minArgs) + " argument(s)");
            return fn(v, a);
        };
        // Pass minArgs to makeMethod too: the positional guard above catches an under-arity POSITIONAL
        // call, but a keyword call that skips a required leading arg (e.g. `m.replace(new="x")`) is
        // caught inside makeMethod before it None-fills the hole. (A05-2.)
        return makeMethod(vm, nm, std::move(params), std::move(guarded), std::vector<Handle>{self}, minArgs);
    };
    auto recvStr = [](KiritoVM& vm, Handle self) -> const StrVal& {
        return static_cast<StrVal&>(vm.arena().deref(self));
    };
    auto recv = [recvStr](KiritoVM& vm, Handle self) -> const std::string& { return recvStr(vm, self).value(); };
    // The part of the String that the optional [start[, end]] arguments (args[from] onward) select, and
    // its byte offset. None if the start lies past the end: not even "" is found there.
    using Window = std::optional<std::pair<std::string_view, std::size_t>>;
    auto window = [](KiritoVM& vm, std::span<const Handle> a, std::size_t from, const StrVal& s) -> Window {
        std::size_t lo = 0, hi = s.value().size();
        if (a.size() > from && vm.arena().deref(a[from]).kind() != ValueKind::None) {
            const int64_t start = argInt(vm, a[from], "start");
            if (start > byteToCpIndex(s, hi)) return std::nullopt;
            lo = cpIndexToByte(s, start);
        }
        if (a.size() > from + 1 && vm.arena().deref(a[from + 1]).kind() != ValueKind::None)
            hi = cpIndexToByte(s, argInt(vm, a[from + 1], "end"));
        if (hi < lo) return std::nullopt;
        return std::pair(std::string_view(s.value()).substr(lo, hi - lo), lo);
    };

    // Code-point-aware case conversion (handles ASCII + Latin-1 + Latin Extended-A, so Polish and
    // most European text map correctly, not just ASCII).
    auto mapCase = [](const std::string& s, unsigned (*fn)(unsigned)) {
        std::string out;
        out.reserve(s.size());
        for (std::size_t st : utf8Starts(s)) utf8Encode(fn(utf8DecodeAt(s, st)), out);
        return out;
    };
    if (name == "encode")
        return bind("encode", {"encoding"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::string enc = "utf-8";
            if (!a.empty() && vm.arena().deref(a[0]).kind() != ValueKind::None) enc = asStr(vm, a[0], "encode");
            return vm.alloc(std::make_unique<BytesVal>(bytesutil::encode(recv(vm, self), enc)));
        });
    // apply(fn) — a new String with `fn` applied to each character (fn takes/returns a String).
    if (name == "apply")
        return bindReq("apply", 1, {"fn"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Handle fn = a[0];
            std::string s = recv(vm, self);                  // copy: immutable, GC-safe across calls
            std::vector<std::size_t> starts = utf8Starts(s);
            std::string out;
            for (std::size_t i = 0; i < starts.size(); ++i) {
                std::size_t b = starts[i], e = (i + 1 < starts.size()) ? starts[i + 1] : s.size();
                RootScope rs(vm);                            // root the per-char arg + result across the call
                std::array<Handle, 1> args{rs.add(vm.makeString(s.substr(b, e - b)))};
                const Object& r = vm.arena().deref(rs.add(vm.arena().deref(fn).call(vm, args)));
                if (r.kind() != ValueKind::String) throw KiritoError("String apply: result must be a String");
                out += static_cast<const StrVal&>(r).value();
            }
            return vm.makeString(std::move(out));
        });
    if (name == "upper")
        return bind("upper", {}, [self, recv, mapCase](KiritoVM& vm, std::span<const Handle>) {
            return vm.makeString(mapCase(recv(vm, self), utf8ToUpperCp));
        });
    if (name == "lower")
        return bind("lower", {}, [self, recv, mapCase](KiritoVM& vm, std::span<const Handle>) {
            return vm.makeString(mapCase(recv(vm, self), utf8ToLowerCp));
        });
    if (name == "strip" || name == "lstrip" || name == "rstrip") {
        bool left = name != "rstrip", right = name != "lstrip";
        return bind(std::string(name).c_str(), {"chars"}, [self, recv, left, right, method = std::string(name)](KiritoVM& vm, std::span<const Handle> a) {
            const std::string& s = recv(vm, self);
            // With an optional `chars` argument, trim any of those characters; otherwise whitespace.
            // Match by CODE POINT (not byte) so a multibyte char in `chars` can't peel a shared
            // continuation byte off a multibyte char in `s` and corrupt the UTF-8.
            bool hasChars = !a.empty() && vm.arena().deref(a[0]).kind() != ValueKind::None;
            std::string chars = hasChars ? asStr(vm, a[0], method.c_str()) : std::string();
            std::vector<unsigned> stripCps;
            if (hasChars) for (std::size_t st : utf8Starts(chars)) stripCps.push_back(utf8DecodeAt(chars, st));
            auto isTrim = [&](unsigned cp) {
                if (hasChars) return std::find(stripCps.begin(), stripCps.end(), cp) != stripCps.end();
                return cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f' || cp == '\v';
            };
            auto starts = utf8Starts(s);
            std::size_t n = starts.size(), lo = 0, hi = n;
            if (left) while (lo < hi && isTrim(utf8DecodeAt(s, starts[lo]))) ++lo;
            if (right) while (hi > lo && isTrim(utf8DecodeAt(s, starts[hi - 1]))) --hi;
            std::size_t b = (lo < n) ? starts[lo] : s.size();
            std::size_t e = (hi < n) ? starts[hi] : s.size();
            return vm.makeString(s.substr(b, e - b));
        });
    }
    if (name == "startswith")
        return bindReq("startswith", 1, {"prefix", "start", "end"}, [self, recvStr, window](KiritoVM& vm, std::span<const Handle> a) {
            const StrVal& s = recvStr(vm, self);
            const std::string& p = asStr(vm, a[0], "startswith");
            const Window in = window(vm, a, 1, s);
            return vm.makeBool(in && in->first.starts_with(p));
        });
    if (name == "endswith")
        return bindReq("endswith", 1, {"suffix", "start", "end"}, [self, recvStr, window](KiritoVM& vm, std::span<const Handle> a) {
            const StrVal& s = recvStr(vm, self);
            const std::string& p = asStr(vm, a[0], "endswith");
            const Window in = window(vm, a, 1, s);
            return vm.makeBool(in && in->first.ends_with(p));
        });
    if (name == "replace")
        return bindReq("replace", 2, {"old", "new", "count"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) {
            std::string s = recv(vm, self);
            const std::string& from = asStr(vm, a[0], "replace");
            const std::string& to = asStr(vm, a[1], "replace");
            // Optional count: replace at most that many occurrences (a negative or None means all).
            int64_t count = -1;
            if (a.size() > 2 && vm.arena().deref(a[2]).kind() != ValueKind::None)
                count = argInt(vm, a[2], "replace");
            if (from.empty() && count != 0) {
                // An empty pattern matches at every code-point boundary, so the
                // replacement is interleaved between characters (and at both ends).
                std::string out;
                int64_t done = 0;
                auto starts = utf8Starts(s);
                starts.push_back(s.size());  // boundary after the last character
                std::size_t prev = 0;
                for (std::size_t b : starts) {
                    out.append(s, prev, b - prev);
                    prev = b;
                    if (count >= 0 && done >= count) { break; }
                    out += to;
                    ++done;
                    if (out.size() > kMaxRepeat) throw KiritoError("replace result too large");
                }
                out.append(s, prev, std::string::npos);
                s = std::move(out);
            } else if (!from.empty() && count != 0) {
                std::string out;
                std::size_t pos = 0, prev = 0;
                int64_t done = 0;
                while ((pos = s.find(from, prev)) != std::string::npos) {
                    out.append(s, prev, pos - prev);
                    out += to;
                    if (out.size() > kMaxRepeat) throw KiritoError("replace result too large");
                    prev = pos + from.size();
                    if (count >= 0 && ++done >= count) break;
                }
                out.append(s, prev, std::string::npos);
                s = std::move(out);
            }
            return vm.makeString(std::move(s));
        });
    if (name == "count")
        return bindReq("count", 1, {"sub", "start", "end"}, [self, recvStr, window](KiritoVM& vm, std::span<const Handle> a) {
            const StrVal& s = recvStr(vm, self);
            const std::string& sub = asStr(vm, a[0], "count");
            const Window in = window(vm, a, 1, s);
            if (!in) return vm.makeInt(0);
            const auto [text, lo] = *in;
            // The empty string occurs at every code-point boundary (so "abc".count("") == 4: before each
            // character and after the last).
            if (sub.empty()) return vm.makeInt(byteToCpIndex(s, lo + text.size()) - byteToCpIndex(s, lo) + 1);
            int64_t n = 0;
            for (std::size_t pos = text.find(sub); pos != std::string_view::npos; pos = text.find(sub, pos + sub.size()))
                ++n;
            return vm.makeInt(n);
        });
    if (name == "find")
        return bindReq("find", 1, {"sub", "start", "end"}, [self, recvStr, window](KiritoVM& vm, std::span<const Handle> a) {
            const StrVal& s = recvStr(vm, self);
            const std::string& sub = asStr(vm, a[0], "find");
            const Window in = window(vm, a, 1, s);
            const std::size_t at = in ? in->first.find(sub) : std::string_view::npos;
            return vm.makeInt(at == std::string_view::npos ? -1 : byteToCpIndex(s, in->second + at));
        });
    if (name == "split")
        return bind("split", {"sep", "maxsplit"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) {
            const std::string& s = recv(vm, self);
            // Optional maxsplit: at most that many splits (so at most maxsplit+1 fields); a None or
            // negative value means unlimited. The separator may be the first or, with no separator,
            // the second positional argument is the maxsplit.
            bool noSep = a.empty() || vm.arena().deref(a[0]).kind() == ValueKind::None;
            int64_t maxsplit = -1;
            std::size_t maxIdx = noSep ? (a.empty() ? 0 : 1) : 1;
            if (a.size() > maxIdx && vm.arena().deref(a[maxIdx]).kind() != ValueKind::None)
                maxsplit = argInt(vm, a[maxIdx], "split");
            // Root the result list ONCE (not each field): with card marking the promoted list's
            // minor rescan is O(new fields), so a big split no longer walks an O(N) tempRoots set.
            RootScope rs(vm);
            Handle lh = rs.add(vm.alloc(std::make_unique<ListVal>()));
            auto push = [&](std::string t) {
                Handle sh = vm.makeString(std::move(t));  // may GC; lh is rooted, prior fields safe
                static_cast<ListVal&>(vm.arena().deref(lh)).append(vm.arena(), sh);
            };
            int64_t splits = 0;
            auto reached = [&] { return maxsplit >= 0 && splits >= maxsplit; };
            if (noSep) {
                std::size_t i = 0, n = s.size();
                while (i < n) {
                    while (i < n && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
                    if (i >= n) break;
                    if (reached()) {  // remaining text is the final field — keep its trailing whitespace
                        push(s.substr(i, n - i));
                        break;
                    }
                    std::size_t start = i;
                    while (i < n && !std::isspace(static_cast<unsigned char>(s[i]))) ++i;
                    push(s.substr(start, i - start));
                    ++splits;
                }
            } else {
                const std::string& sep = asStr(vm, a[0], "split");
                if (sep.empty()) throw KiritoError("empty separator");
                std::size_t pos, prev = 0;
                while (!reached() && (pos = s.find(sep, prev)) != std::string::npos) {
                    push(s.substr(prev, pos - prev));
                    prev = pos + sep.size();
                    ++splits;
                }
                push(s.substr(prev));
            }
            return lh;
        });
    if (name == "join")
        return bindReq("join", 1, {"iterable"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) {
            std::string sep = recv(vm, self);   // copy: the stream below allocates (a user _str_)
            std::string out;
            bool first = true;
            streamIterate(vm, a[0], "join expects an iterable", [&](Handle h) {  // streams a lazy source
                if (!first) out += sep;
                first = false;
                out += asStr(vm, h, "join");
                if (out.size() > kMaxRepeat) throw KiritoError("join result too large");
                return true;
            });
            return vm.makeString(std::move(out));
        });
    if (name == "format")
        return makeMethod(vm, "format", {}, [self, recv](KiritoVM& vm, std::span<const Handle> a) {
            const std::string& tmpl = recv(vm, self);
            std::string out;
            std::size_t auto_i = 0;
            for (std::size_t i = 0; i < tmpl.size(); ++i) {
                if (tmpl[i] == '{') {
                    if (i + 1 < tmpl.size() && tmpl[i + 1] == '{') { out += '{'; ++i; continue; }
                    std::size_t close = tmpl.find('}', i);
                    if (close == std::string::npos) throw KiritoError("unmatched '{' in format string");
                    std::string spec = tmpl.substr(i + 1, close - i - 1);
                    std::size_t idx;
                    if (spec.empty()) {
                        idx = auto_i++;
                    } else {
                        for (char ch : spec)
                            if (ch < '0' || ch > '9') throw KiritoError("format field must be an index");
                        try { idx = toSize(std::stoull(spec)); }
                        catch (const std::out_of_range&) { throw KiritoError("format index out of range"); }
                    }
                    if (idx >= a.size()) throw KiritoError("format index out of range");
                    out += vm.stringify(a[idx]);
                    i = close;
                } else if (tmpl[i] == '}') {
                    if (i + 1 >= tmpl.size() || tmpl[i + 1] != '}')
                        throw KiritoError("single '}' in format string");
                    out += '}';
                    ++i;
                } else {
                    out += tmpl[i];
                }
            }
            return vm.makeString(std::move(out));
        }, std::vector<Handle>{self}, 0, Arity::Variadic);
    // index(sub[, start[, end]]): like find but throws if not found.
    if (name == "index")
        return bindReq("index", 1, {"sub", "start", "end"}, [self, recvStr, window](KiritoVM& vm, std::span<const Handle> a) {
            const StrVal& s = recvStr(vm, self);
            const std::string& sub = asStr(vm, a[0], "index");
            const Window in = window(vm, a, 1, s);
            const std::size_t at = in ? in->first.find(sub) : std::string_view::npos;
            if (at == std::string_view::npos) throw KiritoError("substring not found");
            return vm.makeInt(byteToCpIndex(s, in->second + at));
        });
    if (name == "rfind" || name == "rindex") {
        bool raise = name == "rindex";
        return bindReq(std::string(name), 1, {"sub", "start", "end"}, [self, recvStr, raise, window](KiritoVM& vm, std::span<const Handle> a) {
            const StrVal& s = recvStr(vm, self);
            const std::string& sub = asStr(vm, a[0], raise ? "rindex" : "rfind");
            const Window in = window(vm, a, 1, s);
            const std::size_t at = in ? in->first.rfind(sub) : std::string_view::npos;
            if (at == std::string_view::npos) {
                if (raise) throw KiritoError("substring not found");
                return vm.makeInt(-1);
            }
            return vm.makeInt(byteToCpIndex(s, in->second + at));
        });
    }
    // Character-class predicates (non-empty string, all code points satisfy the test).
    auto classify = [&](const char* nm, bool (*test)(unsigned)) {
        return bind(nm, {}, [self, recv, test](KiritoVM& vm, std::span<const Handle>) -> Handle {
            const std::string& s = recv(vm, self);
            if (s.empty()) return vm.makeBool(false);
            for (std::size_t st : utf8Starts(s)) if (!test(utf8DecodeAt(s, st))) return vm.makeBool(false);
            return vm.makeBool(true);
        });
    };
    if (name == "isdigit") return classify("isdigit", [](unsigned c) { return c >= '0' && c <= '9'; });
    if (name == "isalpha") return classify("isalpha", [](unsigned c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80; });  // non-ASCII letters count
    if (name == "isalnum") return classify("isalnum", [](unsigned c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80; });
    if (name == "isspace") return classify("isspace", [](unsigned c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; });
    // islower/isupper: ignore uncased chars, require >=1 cased char, and every
    // cased char must be of the requested case. (A char is "cased" if it has a different upper/lower form.)
    auto caseClassify = [&](const char* nm, bool wantLower) {
        return bind(nm, {}, [self, recv, wantLower](KiritoVM& vm, std::span<const Handle>) -> Handle {
            const std::string& s = recv(vm, self);
            bool hasCased = false;
            for (std::size_t st : utf8Starts(s)) {
                unsigned c = utf8DecodeAt(s, st);
                bool isLowerCased = utf8ToUpperCp(c) != c;   // has an uppercase form -> a lowercase letter
                bool isUpperCased = utf8ToLowerCp(c) != c;   // has a lowercase form -> an uppercase letter
                if (!isLowerCased && !isUpperCased) continue;  // uncased: ignore
                hasCased = true;
                if (wantLower ? !isLowerCased : !isUpperCased) return vm.makeBool(false);
            }
            return vm.makeBool(hasCased);
        });
    };
    if (name == "islower") return caseClassify("islower", true);
    if (name == "isupper") return caseClassify("isupper", false);
    // removeprefix / removesuffix.
    if (name == "removeprefix")
        return bindReq("removeprefix", 1, {"prefix"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) {
            const std::string& s = recv(vm, self);
            const std::string& p = asStr(vm, a[0], "removeprefix");
            if (s.size() >= p.size() && s.compare(0, p.size(), p) == 0) return vm.makeString(s.substr(p.size()));
            return vm.makeString(s);
        });
    if (name == "removesuffix")
        return bindReq("removesuffix", 1, {"suffix"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) {
            const std::string& s = recv(vm, self);
            const std::string& p = asStr(vm, a[0], "removesuffix");
            if (!p.empty() && s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0)
                return vm.makeString(s.substr(0, s.size() - p.size()));
            return vm.makeString(s);
        });
    // Padding/alignment by code-point width.
    if (name == "ljust" || name == "rjust" || name == "center") {
        std::string op(name);
        return bind(op.c_str(), {"width", "fillchar"}, [self, recv, op](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const std::string& s = recv(vm, self);
            if (a.empty() || vm.arena().deref(a[0]).kind() != ValueKind::Integer)
                throw KiritoError(op + " expects an Integer width");
            int64_t width = static_cast<const IntVal&>(vm.arena().deref(a[0])).value();
            if (static_cast<uint64_t>(width < 0 ? 0 : width) > kMaxRepeat)
                throw KiritoError(op + " width too large");
            std::string fill = a.size() > 1 ? asStr(vm, a[1], op.c_str()) : " ";
            if (utf8Length(fill) != 1) throw KiritoError(op + " fill must be a single character");
            int64_t pad = width - static_cast<int64_t>(utf8Length(s));
            if (pad <= 0) return vm.makeString(s);
            // The width bound above is a CODE-POINT count, but a fill char is up to 4 UTF-8 bytes, so
            // bound the produced byte length too (else the buffer can reach ~4x the intended cap).
            if (static_cast<uint64_t>(pad) > kMaxRepeat / fill.size())
                throw KiritoError(op + " result too large");
            auto rep = [&](int64_t n) { std::string r; for (int64_t i = 0; i < n; ++i) r += fill; return r; };
            if (op == "ljust") return vm.makeString(s + rep(pad));
            if (op == "rjust") return vm.makeString(rep(pad) + s);
            return vm.makeString(rep(pad / 2) + s + rep(pad - pad / 2));  // center
        });
    }
    if (name == "zfill")
        return bind("zfill", {"width"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const std::string& s = recv(vm, self);
            if (a.empty() || vm.arena().deref(a[0]).kind() != ValueKind::Integer)
                throw KiritoError("zfill expects an Integer width");
            int64_t width = static_cast<const IntVal&>(vm.arena().deref(a[0])).value();
            if (static_cast<uint64_t>(width < 0 ? 0 : width) > kMaxRepeat)
                throw KiritoError("zfill width too large");
            int64_t pad = width - static_cast<int64_t>(utf8Length(s));
            if (pad <= 0) return vm.makeString(s);
            // Keep a leading sign in front of the zero padding.
            std::string sign, body = s;
            if (!s.empty() && (s[0] == '+' || s[0] == '-')) { sign = s.substr(0, 1); body = s.substr(1); }
            return vm.makeString(sign + std::string(static_cast<std::size_t>(pad), '0') + body);
        });
    if (name == "partition" || name == "rpartition") {
        bool right = name == "rpartition";
        return bindReq(std::string(name), 1, {"sep"}, [self, recv, right](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const std::string& s = recv(vm, self);
            const std::string& sep = asStr(vm, a[0], right ? "rpartition" : "partition");
            if (sep.empty()) throw KiritoError("empty separator");
            std::size_t pos = right ? s.rfind(sep) : s.find(sep);
            RootScope rs(vm);
            auto t = std::make_unique<ListVal>();
            if (pos == std::string::npos) {
                t->elems.push_back(rs.add(vm.makeString(right ? "" : s)));
                t->elems.push_back(rs.add(vm.makeString("")));
                t->elems.push_back(rs.add(vm.makeString(right ? s : "")));
            } else {
                t->elems.push_back(rs.add(vm.makeString(s.substr(0, pos))));
                t->elems.push_back(rs.add(vm.makeString(sep)));
                t->elems.push_back(rs.add(vm.makeString(s.substr(pos + sep.size()))));
            }
            return vm.alloc(std::move(t));
        });
    }
    // levenshtein(other): the Unicode (code-point) edit distance to another String -> Integer, or to
    // EACH String in a List -> a List of Integers (the source is decoded once, reused per candidate).
    if (name == "levenshtein")
        return bindReq("levenshtein", 1, {"other"}, [self, recv](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::vector<uint32_t> src = strCodepoints(recv(vm, self));
            const Object& arg = vm.arena().deref(a[0]);
            if (arg.kind() == ValueKind::String)
                return vm.makeInt(levenshteinDistance(src, strCodepoints(static_cast<const StrVal&>(arg).value())));
            if (arg.kind() == ValueKind::List) {
                RootScope rs(vm);
                auto out = std::make_unique<ListVal>();
                for (Handle e : static_cast<const ListVal&>(arg).elems) {
                    const Object& eo = vm.arena().deref(e);
                    if (eo.kind() != ValueKind::String)
                        throw KiritoError("levenshtein: the List must contain only Strings");
                    out->elems.push_back(rs.add(vm.makeInt(
                        levenshteinDistance(src, strCodepoints(static_cast<const StrVal&>(eo).value())))));
                }
                return vm.alloc(std::move(out));
            }
            throw KiritoError("levenshtein expects a String or a List of Strings");
        });
    return Object::getAttr(vm, self, name);
}

inline std::vector<std::string> StrVal::inspectMembers() const {
    return {
        "apply(fn) -> String", "center(width, fillchar) -> String",
        "count(sub, start, end) -> Integer", "encode(encoding) -> Bytes",
        "endswith(suffix, start, end) -> Bool", "find(sub, start, end) -> Integer",
        "format(...) -> String", "index(sub, start, end) -> Integer",
        "isalnum() -> Bool", "isalpha() -> Bool", "isdigit() -> Bool", "islower() -> Bool",
        "isspace() -> Bool", "isupper() -> Bool", "join(iterable) -> String",
        "levenshtein(other) -> Integer|List", "ljust(width, fillchar) -> String", "lower() -> String",
        "lstrip(chars) -> String", "partition(sep) -> List", "removeprefix(prefix) -> String",
        "removesuffix(suffix) -> String", "replace(old, new, count) -> String",
        "rfind(sub, start, end) -> Integer", "rindex(sub, start, end) -> Integer",
        "rjust(width, fillchar) -> String", "rpartition(sep) -> List", "rstrip(chars) -> String",
        "split(sep, maxsplit) -> List", "startswith(prefix, start, end) -> Bool",
        "strip(chars) -> String", "upper() -> String", "zfill(width) -> String",
    };
}

// --- List slice / contains, Dict / Set contains ----------------------------------------------

inline Handle ListVal::slice(KiritoVM& vm, Handle s, Handle e, Handle st) {
    auto result = std::make_unique<ListVal>();
    for (int64_t i : sliceIndices(vm, static_cast<int64_t>(elems.size()), s, e, st))
        result->elems.push_back(elems[static_cast<std::size_t>(i)]);  // existing handles, reachable from this list
    return vm.alloc(std::move(result));
}
// Value equality that respects a user class's `_eq_` (so `in`, `index`, `count`, `remove` on a List
// agree with the `==` operator), falling back to structural equality. Tries either operand's `_eq_`
// (matching `x == e or e == x`), so it works regardless of which side is the instance.
inline bool kiEquals(KiritoVM& vm, Handle a, Handle b) {
    auto viaEq = [&](Handle x, Handle y) -> std::optional<bool> {
        Object& o = vm.arena().deref(x);
        if (o.kind() == ValueKind::Instance)
            if (auto* inst = dynamic_cast<InstanceValue*>(&o); inst && inst->findMethod(vm.arena(), "_eq_"))
                return vm.arena().deref(o.binary(vm, BinOp::Eq, x, y)).truthy();
        return std::nullopt;
    };
    if (auto r = viaEq(a, b)) return *r;
    if (auto r = viaEq(b, a)) return *r;
    Object& oa = vm.arena().deref(a);
    Object& ob = vm.arena().deref(b);
    // Containers compare element-wise with VM-aware equality, so a nested instance's _eq_ is honored
    // (the VM-less Object::equals would fall back to identity for instance elements/values). The
    // identity short-circuit applies only to containers — scalars must not (NaN != NaN).
    if (oa.kind() == ValueKind::List && ob.kind() == ValueKind::List) {
        if (&oa == &ob) return true;                         // same list object (cycle/self-reference)
        auto& la = static_cast<ListVal&>(oa);
        auto& lb = static_cast<ListVal&>(ob);
        if (la.elems.size() != lb.elems.size()) return false;
        EqualsGuard guard;                                   // cyclic-structure depth guard
        RootScope rs(vm);   // a user `_eq_` may resize either list or drop the last reference to it
        rs.add(a);
        rs.add(b);
        for (std::size_t i = 0; i < la.elems.size() && i < lb.elems.size(); ++i)
            if (!kiEquals(vm, la.elems[i], lb.elems[i])) return false;
        return la.elems.size() == lb.elems.size();
    }
    if (const auto r = rangeEqualsList(vm, a, b)) return *r;
    if (oa.kind() == ValueKind::Dict && ob.kind() == ValueKind::Dict) {
        if (&oa == &ob) return true;                         // same dict object (cycle/self-reference)
        auto& da = static_cast<DictVal&>(oa);
        auto& db = static_cast<DictVal&>(ob);
        auto pa = da.pairs();
        if (pa.size() != db.pairs().size()) return false;
        EqualsGuard guard;
        RootScope rs(vm);   // a user `_eq_` may empty either dict or drop the last reference to it
        rs.add(a);
        rs.add(b);
        for (const auto& [k, v] : pa) { rs.add(k); rs.add(v); }
        for (const auto& [k, v] : pa) {                      // keys are hashable scalars -> structural lookup
            const Handle* vb = db.find(vm.arena(), k);
            if (!vb || !kiEquals(vm, v, *vb)) return false;
        }
        return true;
    }
    if (oa.kind() == ValueKind::Set && ob.kind() == ValueKind::Set) {
        RootScope rs(vm);   // a user `_hash_`/`_eq_` may drop the last reference to either set
        rs.add(a);
        rs.add(b);
        return oa.equals(vm.arena(), ob);                    // elements are hashable -> structural lookup
    }
    if (oa.kind() == ValueKind::Slice && ob.kind() == ValueKind::Slice) {
        const auto& sa = static_cast<const SliceVal&>(oa);
        const auto& sb = static_cast<const SliceVal&>(ob);
        EqualsGuard guard;
        RootScope rs(vm);
        rs.add(a);
        rs.add(b);
        return kiEquals(vm, sa.startH(), sb.startH()) && kiEquals(vm, sa.stopH(), sb.stopH()) &&
               kiEquals(vm, sa.stepH(), sb.stepH());
    }
    // Cross-type equality must stay symmetric: if oa.equals(ob) says no but ob would recognize oa
    // (e.g. 2 == Complex(2, 0): the Integer doesn't know about Complex, but the Complex does), give
    // the other side a chance. Skip when kinds match — same-kind dispatch is already symmetric.
    if (oa.equals(vm.arena(), ob)) return true;
    if (oa.kind() != ob.kind()) return ob.equals(vm.arena(), oa);
    return false;
}

inline bool ListVal::contains(KiritoVM& vm, Handle value) {
    // Search a GC-rooted snapshot: kiEquals may run a user _eq_ that reallocs/mutates this List, which
    // would dangle a live iterator over `elems` (A09-1); rooting keeps the handles alive if a reentrant
    // clear()+GC drops them.
    RootScope rs(vm);
    std::vector<Handle> snap = elems;
    for (Handle h : snap) rs.add(h);
    for (Handle h : snap)
        if (kiEquals(vm, h, value)) return true;
    return false;
}
inline bool DictVal::contains(KiritoVM& vm, Handle key) {
    return find(vm.arena(), key) != nullptr;
}
inline bool SetVal::contains(KiritoVM& vm, Handle value) {
    return contains(vm.arena(), value);
}

// --- Classes & instances ---------------------------------------------------------------------

inline Handle ClassValue::call(KiritoVM& vm, std::span<const Handle> args) {
    return callFull(vm, args, {});
}

inline Handle ClassValue::callFull(KiritoVM& vm, std::span<const Handle> args,
                                   std::span<const NamedArg> named) {
    auto inst = std::make_unique<InstanceValue>();
    inst->cls = selfHandle;
    inst->className = name;
    inst->ownerVM_ = &vm;   // the VM that owns this instance — used by _hash_/_eq_/_bool_ (multi-VM safe)
    // Cache the dunder-availability flags now, walking the class chain once (single-sourced with
    // serde::rebuild via cacheDunderFlags). Dict/Set hot paths then read a plain bool.
    inst->cacheDunderFlags(*this, vm.arena());
    Handle instH = vm.alloc(std::move(inst));
    static_cast<InstanceValue&>(vm.arena().deref(instH)).selfHandle = instH;
    if (const Handle* init = findMethod(vm.arena(), "_init_")) {
        RootScope rs(vm);
        rs.add(instH);
        Handle initH = rs.add(*init);
        std::vector<Handle> full;
        full.reserve(args.size() + 1);
        full.push_back(instH);
        for (Handle a : args) full.push_back(a);
        Object& initObj = vm.arena().deref(initH);
        // A Kirito `_init_` binds keyword args; a native `_init_` (rare) takes positional only.
        // hiddenLeading=1: the prepended `self` is subtracted from arity-error counts (A09-3).
        if (initObj.kind() == ValueKind::Function)
            static_cast<KiFunction&>(initObj).callFull(vm, full, named, /*hiddenLeading=*/1);
        else
            initObj.call(vm, full);
    } else if (!named.empty() || !args.empty()) {
        throw KiritoError(name + "() takes no arguments (no _init_ defined)");
    }
    return instH;
}

// Build a bound method: a kwarg-aware callable that prepends `receiver` to the args, then invokes
// `methodH` (a Kirito function via callFull with kwargs, or a native via positional call). Shared by
// instance and `_super_` attribute lookup so the receiver-binding protocol lives in exactly one place.
inline Handle makeBoundMethod(KiritoVM& vm, std::string name, Handle receiver, Handle methodH) {
    return vm.alloc(std::make_unique<NativeFunction>(
        std::move(name),
        NativeFnKw{[receiver, methodH](KiritoVM& vm, std::span<const Handle> args,
                                       std::span<const NamedArg> named) -> Handle {
            std::vector<Handle> full;
            full.reserve(args.size() + 1);
            full.push_back(receiver);
            for (Handle a : args) full.push_back(a);
            // Route through applyCall — the ONE call-dispatch — so a native-backed method honours
            // keyword args, defaults, and arity checks exactly like a direct call, instead of silently
            // dropping every keyword (the old `m.call(vm, full)` positional-only path). hiddenLeading=1:
            // the prepended `self` is subtracted from any arity-error counts (A09-3).
            return applyCall(vm, methodH, full, named, /*hiddenLeading=*/1);
        }},
        std::vector<Handle>{receiver, methodH}));
}

inline Handle InstanceValue::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    auto it = attrs.find(name);   // transparent lookup: no temporary std::string on the hot read path
    if (it != attrs.end()) return it->second;
    const auto& klass = static_cast<const ClassValue&>(vm.arena().deref(cls));
    const Handle* method = klass.findMethod(vm.arena(), std::string(name));
    if (!method)
        throw KiritoError("'" + className + "' object has no attribute '" + std::string(name) + "'");
    Handle methodH = *method;
    // A non-callable class member (`var n = 5` in the class body) is a shared class attribute:
    // return the value itself. Only functions bind as methods (receiver prepended).
    {
        ValueKind mk = vm.arena().deref(methodH).kind();
        if (mk != ValueKind::Function && mk != ValueKind::NativeFunction) return methodH;
    }
    // Return a bound method: a callable that prepends the receiver before invoking the function. It
    // is kwarg-aware so `obj.method(x, k = 1)` forwards keyword arguments to the underlying Kirito
    // function — method calls accept keywords exactly like plain function calls.
    return makeBoundMethod(vm, std::string(name), self, methodH);
}

// Attribute writes on an instance / a module: barriered against the arena of the VM doing the write,
// which is why they live here rather than inline in class_value.hpp / module.hpp (KiritoVM is
// incomplete there). A module is a per-VM singleton that outlives the values bound into it, so once
// promoted it is a permanent old->young store site.
inline void InstanceValue::setAttr(KiritoVM& vm, std::string_view name, Handle value) {
    gcWriteBarrier(vm.arena(), this, value);
    attrs[std::string(name)] = value;
}
inline void ModuleValue::setAttr(KiritoVM& vm, std::string_view name, Handle value) {
    gcWriteBarrier(vm.arena(), this, value);
    members[std::string(name)] = value;
}

inline Handle SuperValue::getAttr(KiritoVM& vm, Handle, std::string_view name) {
    // Resolve the named method starting at startClass (the base of the current method's class), then
    // bind it to the ORIGINAL instance so the inherited method runs against the real self.
    const auto& base = static_cast<const ClassValue&>(vm.arena().deref(startClass));
    const Handle* method = base.findMethod(vm.arena(), std::string(name));
    if (!method)
        throw KiritoError("'super' object has no attribute '" + std::string(name) + "'");
    Handle methodH = *method;
    {
        // Same rule as instance lookup: a non-callable member is a plain value, not a method.
        ValueKind mk = vm.arena().deref(methodH).kind();
        if (mk != ValueKind::Function && mk != ValueKind::NativeFunction) return methodH;
    }
    return makeBoundMethod(vm, std::string(name), instance, methodH);
}

// --- `_hash_` / `_eq_` / `_bool_` opt-in on user classes ---------------------------------------
// These slots are const with no VM arg (Dict/Set call them deep, and every `if`/`while`/`and`/
// `or`/`not`/`Bool(x)` reaches `truthy()`), so the Kirito method needs a VM to run. The instance
// carries its OWNING VM (`ownerVM_`, set at instantiation) and dispatches through it — so two VMs
// coexisting on one thread never cross-dispatch (A19.1-1); `activeVM()` is only a null fallback.
// The instance also stashes a bool at instantiation so the hot path checks a plain field, not a lookup.

// `_bool_(self) -> Bool` — user-defined truthiness. Every conditional expression that reaches an
// instance eventually calls truthy(); if the class defines `_bool_`, call it and require a Bool
// return. Without `_bool_`, an instance is always truthy (the historical, additive-safe default).
inline bool InstanceValue::truthy() const {
    if (!hasBoolDunder) return true;
    KiritoVM* vm = ownerVM_ ? ownerVM_ : KiritoVM::activeVM();   // owner first — multi-VM safe (A19.1-1)
    if (!vm)
        throw KiritoError("_bool_ requires an active interpreter context");
    const Handle* m = findMethod(vm->arena(), "_bool_");
    if (!m) return true;   // defensive: the cache flag says it exists, but a rebound class could differ
    RootScope rs(*vm);
    Handle sh = rs.add(selfHandle);
    Handle mh = rs.add(*m);
    std::vector<Handle> args{sh};
    Handle out = vm->arena().deref(mh).call(*vm, args);
    const Object& r = vm->arena().deref(out);
    if (r.kind() != ValueKind::Bool)
        throw KiritoError("'" + className + "'._bool_ must return a Bool, got '" + r.typeName() + "'");
    return static_cast<const BoolVal&>(r).value();
}

inline HashValue InstanceValue::hash() const {
    KiritoVM* vm = ownerVM_ ? ownerVM_ : KiritoVM::activeVM();   // owner first — multi-VM safe (A19.1-1)
    if (!vm)
        throw KiritoError("_hash_ requires an active interpreter context");
    const Handle* m = findMethod(vm->arena(), "_hash_");
    if (!m)
        throw unhashableError(className);
    // Root the receiver + method through the call; a nested collection during the callee could
    // otherwise sweep them out from under us.
    RootScope rs(*vm);
    Handle sh = rs.add(selfHandle);
    Handle mh = rs.add(*m);
    std::vector<Handle> args{sh};
    Handle out = vm->arena().deref(mh).call(*vm, args);
    const Object& r = vm->arena().deref(out);
    if (r.kind() != ValueKind::Integer)
        throw KiritoError("'" + className + "'._hash_ must return an Integer, got '" + r.typeName() + "'");
    // Fold the signed Integer into size_t: negative values wrap via reinterpret; Dict/Set only need
    // "equal objects yield the same bucket", not any specific numeric identity.
    return hashmix::hashInt(static_cast<const IntVal&>(r).value());
}

// Structural equality on user instances remains IDENTITY by default — deliberately, so that adding
// `_hash_` to a class is a strictly-additive change (an existing Dict/Set that stored instances
// keeps its lookup semantics). If a class ALSO defines `_eq_`, we consult it here so the invariant
// "`a == b` → hash(a) == hash(b)" holds inside Dict/Set — a `_hash_` implementation that returns
// the same value for equal-by-`_eq_` objects then makes Dict/Set behave value-based.
//
// Ask `inst`'s `_eq_` about `other`, which may be any value. False without an `_eq_`.
inline bool askEq(const ObjectArena& arena, const InstanceValue& inst, Handle other) {
    if (!inst.hasEqDunder) return false;
    KiritoVM* vm = inst.ownerVM_ ? inst.ownerVM_ : KiritoVM::activeVM();   // owner first — multi-VM safe (A19.1-1)
    const Handle* m = vm ? inst.findMethod(arena, "_eq_") : nullptr;
    if (!m) return false;
    RootScope rs(*vm);
    std::array<Handle, 2> args{rs.add(inst.selfHandle), rs.add(other)};
    Handle result = vm->arena().deref(rs.add(*m)).call(*vm, args);
    return vm->arena().deref(result).truthy();
}
inline bool InstanceValue::equals(const ObjectArena& arena, const Object& other) const {
    if (this == &other) return true;
    // Every NativeClass (DateTime/Bytes/Matrix/…) ALSO reports ValueKind::Instance, so a kind check is not
    // enough. Only an instance knows its own handle; with a handle at hand, call askEq about any value.
    const auto* rhs = dynamic_cast<const InstanceValue*>(&other);
    return rhs && askEq(arena, *this, rhs->selfHandle);
}

inline bool instanceKeysEqual(const ObjectArena& arena, Handle stored, Handle key) {
    auto accepts = [&](Handle x, Handle y) {
        const Object& o = arena.deref(x);
        const auto* inst = dynamic_cast<const InstanceValue*>(&o);
        return inst ? askEq(arena, *inst, y) : o.equals(arena, arena.deref(y));
    };
    return accepts(stored, key) || accepts(key, stored);
}

// Invoke a class method named `method` with [self, args...]; throws `notFound` if the class chain
// lacks it. Used by the operator-protocol slots below.
inline Handle invokeOp(KiritoVM& vm, InstanceValue& inst, const char* method,
                       std::span<const Handle> args, const std::string& notFound) {
    const Handle* m = inst.findMethod(vm.arena(), method);
    if (!m) throw KiritoError(notFound);
    RootScope rs(vm);
    Handle mh = rs.add(*m);
    std::vector<Handle> full;
    full.reserve(args.size() + 1);
    full.push_back(inst.selfHandle);
    for (Handle a : args) full.push_back(rs.add(a));
    // `self` is a hidden leading argument: an arity error counts only what the caller passed.
    return applyCall(vm, mh, full, {}, /*hiddenLeading=*/1);
}

inline Handle InstanceValue::binary(KiritoVM& vm, BinOp op, Handle, Handle rhs) {
    std::array<Handle, 1> a{rhs};
    return invokeOp(vm, *this, binOpMethod(op), a,
                    "'" + className + "' has no operator '" + binOpMethod(op) + "'");
}
inline Handle InstanceValue::unary(KiritoVM& vm, UnOp op, Handle) {
    return invokeOp(vm, *this, unOpMethod(op), {},
                    "'" + className + "' has no operator '" + unOpMethod(op) + "'");
}
inline Handle InstanceValue::call(KiritoVM& vm, std::span<const Handle> args) {
    return invokeOp(vm, *this, "_call_", args, "'" + className + "' object is not callable");
}
inline Handle InstanceValue::callKw(KiritoVM& vm, std::span<const Handle> args,
                                    std::span<const NamedArg> named) {
    // Calling an instance dispatches to _call_, forwarding keyword arguments (kwargs everywhere).
    if (named.empty()) return call(vm, args);
    const Handle* m = findMethod(vm.arena(), "_call_");
    if (!m) throw KiritoError("'" + className + "' object is not callable");
    RootScope rs(vm);
    Handle mh = rs.add(*m);
    std::vector<Handle> full;
    full.reserve(args.size() + 1);
    full.push_back(selfHandle);
    for (Handle a : args) full.push_back(rs.add(a));
    Object& mo = vm.arena().deref(mh);
    if (mo.kind() == ValueKind::Function)
        return static_cast<KiFunction&>(mo).callFull(vm, full, named, /*hiddenLeading=*/1);
    throw KiritoError("'" + className + "' _call_ does not accept keyword arguments");
}
inline Handle InstanceValue::getItem(KiritoVM& vm, std::span<const Handle> keys) {
    return invokeOp(vm, *this, "_getitem_", keys, "'" + className + "' object is not indexable");
}
// A single-axis slice `x[a:b:c]` on an instance is delivered to `_getitem_` as ONE Slice value, so a
// class handles single- AND multi-axis slicing uniformly through `_getitem_` (inspecting Slice args)
// — no separate slice protocol. (Multi-axis `x[a, b:c]` already flows through getItem as mixed keys.)
inline Handle InstanceValue::slice(KiritoVM& vm, Handle start, Handle stop, Handle step) {
    RootScope rs(vm);   // keep the Slice (and its bounds, via children()) alive across the user _getitem_
    Handle s = rs.add(vm.alloc(std::make_unique<SliceVal>(start, stop, step)));
    std::array<Handle, 1> keys{s};
    return getItem(vm, keys);
}
inline void InstanceValue::setItem(KiritoVM& vm, std::span<const Handle> keys, Handle value) {
    std::vector<Handle> args(keys.begin(), keys.end());
    args.push_back(value);
    invokeOp(vm, *this, "_setitem_", args, "'" + className + "' does not support item assignment");
}
inline std::optional<int64_t> InstanceValue::length(KiritoVM& vm) {
    Handle r = invokeOp(vm, *this, "_len_", {}, "'" + className + "' has no length");
    const Object& o = vm.arena().deref(r);
    if (o.kind() != ValueKind::Integer) throw KiritoError("_len_ must return an Integer");
    int64_t v = static_cast<const IntVal&>(o).value();
    if (v < 0) throw KiritoError("_len_ must return a non-negative Integer");  // a native consumer may cast to size_t
    return v;
}
inline bool InstanceValue::contains(KiritoVM& vm, Handle value) {
    std::array<Handle, 1> a{value};
    Handle r = invokeOp(vm, *this, "_contains_", a, "'" + className + "' does not support 'in'");
    return vm.arena().deref(r).truthy();
}

// Pull-based driver for a user class's _iter_/_next_ generator protocol. `iterator_` is whatever
// _iter_ returned (commonly a fresh iterator instance, or `self`); each next() calls its _next_(self)
// and treats a StopIteration raised AT _next_'S OWN FRAME as end-of-stream. Strict (PEP-479): a
// StopIteration that leaks from a deeper call inside _next_ is NOT swallowed — it surfaces as an error,
// so a bug can't masquerade as "iteration finished". roots() exposes the held iterator so a GC during
// an allocating _next_ (or during the owning IterCursor's own construction) can't sweep it (F2).
struct UserLazyIterator : LazyIterator {
    Handle iterator_;
    explicit UserLazyIterator(Handle it) : iterator_(it) {}
    std::optional<Handle> next(KiritoVM& vm) override {
        InstanceValue& it = static_cast<InstanceValue&>(vm.arena().deref(iterator_));
        std::size_t boundary = vm.callDepth() + 1;  // the frame _next_ itself runs in
        try {
            return invokeOp(vm, it, "_next_", {}, "'" + it.className + "' iterator has no _next_ method");
        } catch (KiritoThrow& t) {
            // Only _next_'s OWN raise (t.depth == boundary) ends iteration; a deeper leak propagates.
            // The depth check MUST come first: a native KiritoError carries no live value (`value ==
            // Handle{}`, depth -1), so evaluating isStopIteration(t.value) on it would deref a null
            // handle and throw "dangling handle", CLOBBERING the real error. depth == boundary is only
            // ever true for a Kirito-level `throw` (which does carry a live value), so short-circuiting
            // on it keeps a native error (index-out-of-range, etc.) from _next_ intact with its message.
            if (t.depth == static_cast<int>(boundary) && isStopIteration(vm, t.value)) return std::nullopt;
            throw;
        }
    }
    void roots(std::vector<Handle>& out) override { out.push_back(iterator_); }
};

// The ONE iteration protocol: a class is iterable by defining `_iter_(self)` that returns an ITERATOR —
// either a NATIVE iterator (`iter(<collection>)`, or `range`/`map`/`filter`/`zip`/`enumerate`, all
// ValueKind::Iterator), or a user `_next_`-style iterator (an Instance with a `_next_` method). A bare
// List/range-style collection from `_iter_` is NOT accepted (the old eager shim was retired), so there
// is exactly one way to be iterable — wrap the collection in `iter(...)`.
//
// A pathological cyclic `_iter_` (e.g. `return iter(self)`, which re-enters this on every pulled
// element) is bounded by the native-nesting guard in SourceCursor::next — each level balances the VM
// call-depth guard, so that is the one place the recursion actually accumulates. Here we only classify
// the `_iter_` result.
inline std::unique_ptr<LazyIterator> InstanceValue::lazyIterate(KiritoVM& vm, Handle /*self*/) {
    // Not by kind(): Bytes, BigInt, the _super_() proxy, … are Instance-kind values without a class.
    auto hasNext = [&](const Object& o) {
        const auto* inst = dynamic_cast<const InstanceValue*>(&o);
        return inst && inst->findMethod(vm.arena(), "_next_");
    };
    if (!findMethod(vm.arena(), "_iter_")) return nullptr;
    Handle r = invokeOp(vm, *this, "_iter_", {}, "'" + className + "' is not iterable");
    Object& itObj = vm.arena().deref(r);
    if (hasNext(itObj)) return std::make_unique<UserLazyIterator>(r);
    if (itObj.kind() == ValueKind::Iterator)
        return itObj.lazyIterate(vm, r);  // a native iterator: iter(...) / range / map / filter / …
    throw KiritoError("'" + className + "' _iter_ must return an iterator — call iter(...) on a collection, "
                      "or return an object with a _next_ method");
}

// The whole sequence at once, for a consumer that needs it.
inline std::optional<std::vector<Handle>> InstanceValue::iterate(KiritoVM& vm) {
    const auto lazy = lazyIterate(vm, selfHandle);
    if (!lazy) return std::nullopt;
    RootScope rs(vm);
    return drainLazy(vm, *lazy, rs);
}
inline std::string InstanceValue::str(StringifyCtx& ctx) const {
    if (ctx.vm) {
        const Handle* m = findMethod(ctx.arena, "_str_");
        if (m) {
            if (ctx.active.count(this)) return "<" + className + " object>";  // cycle guard
            RootScope rs(*ctx.vm);
            std::array<Handle, 1> full{selfHandle};
            Handle r = rs.add(ctx.vm->arena().deref(*m).call(*ctx.vm, full));
            const Object& o = ctx.vm->arena().deref(r);
            if (o.kind() == ValueKind::String) return static_cast<const StrVal&>(o).value();
            // `_str_` returned a non-String (another object we must stringify). `ctx.active` only
            // catches a _str_ that returns SELF (or a back-reference); a chain of DISTINCT instances
            // (a._str_ -> b, b._str_ -> c, ...) never repeats, so bound ctx.depth like the container
            // stringifier does, else deep native recursion overflows the C++ stack (a hard crash).
            if (++ctx.depth > 1000) {
                --ctx.depth;
                throw KiritoError("'" + className + "' _str_ recurses too deeply (does _str_ return "
                                  "self or a cycle of objects?)");
            }
            ctx.active.insert(this);
            std::string s = o.str(ctx);
            ctx.active.erase(this);
            --ctx.depth;
            return s;
        }
    }
    return "<" + className + " object>";
}

// --- KiFunction call -------------------------------------------------------------------------

// The canonical type-name a value matches for annotation checks. Built-ins map to their kind;
// user instances report their class name (and inheritance is handled separately by typeMatches).
// Returns a string_view over a string literal (no allocation): this is called per annotated argument
// on the type-checked call path, so returning std::string here allocated a temporary every check.
inline std::string_view annotationTypeName(ValueKind k) {
    switch (k) {
        case ValueKind::None: { return "None"; } break;
        case ValueKind::Bool: { return "Bool"; } break;
        case ValueKind::Integer: { return "Integer"; } break;
        case ValueKind::Float: { return "Float"; } break;
        case ValueKind::String: { return "String"; } break;
        case ValueKind::List: { return "List"; } break;
        case ValueKind::Dict: { return "Dict"; } break;
        case ValueKind::Set: { return "Set"; } break;
        case ValueKind::Function: case ValueKind::NativeFunction: { return "Function"; } break;
        case ValueKind::Module: { return "Module"; } break;
        case ValueKind::Class: { return "Class"; } break;
        default: { return ""; } break;
    }
}

// Does a class whose identity name is `candidate` satisfy a type query `query` (from isinstance / a
// typed catch / a type annotation / a String type-name)? A FULLY-QUALIFIED query (`module:Class`)
// matches only that exact class — this is what makes `isinstance(x, m1.Snowflake)` distinguish m1's
// class from m2's. A BARE query (`Class`) matches by class-part, so it stays backward-compatible: an
// annotation `x: Snowflake`, a `catch Snowflake`, or `isinstance(x, "Snowflake")` still matches a
// same-named class in ANY module. Builtin kind names (no ':') are handled before this by the caller.
inline bool classNameSatisfies(std::string_view candidate, const std::string& query) {
    if (candidate == query) return true;
    if (query.find(':') != std::string::npos) return false;   // qualified query -> exact only
    return classBareName(candidate) == query;                 // bare query -> match the class-part
}

// Does `value` satisfy the single type name `typeName`? Built-in type names match by kind; otherwise
// treat it as a class name and check the instance's class chain (so subclasses pass) — and also accept
// a NativeClass whose typeName equals the annotation. Class-name comparison is qualified-aware (see
// classNameSatisfies). There is no "Any": an empty name (which the callers never pass for a real
// annotation) trivially matches; to accept any value you simply omit the annotation.
inline bool typeMatches(KiritoVM& vm, Handle value, const std::string& typeName) {
    if (typeName.empty()) return true;
    const Object& o = vm.arena().deref(value);
    // "Number" is the pseudo-type the numeric builtins advertise (inspect shows `x: Number`); accept
    // it for Integer or Float so a user annotation `Function(x : Number)` works as documented.
    if (typeName == "Number") return o.kind() == ValueKind::Integer || o.kind() == ValueKind::Float;
    // built-in kind names
    if (annotationTypeName(o.kind()) == typeName) return true;
    // a user instance: walk its class chain by name (inheritance-aware)
    if (o.kind() == ValueKind::Instance) {
        const auto* inst = dynamic_cast<const InstanceValue*>(&o);
        if (inst) {
            Handle cur = inst->cls;
            while (true) {
                const auto& c = static_cast<const ClassValue&>(vm.arena().deref(cur));
                if (classNameSatisfies(c.name, typeName)) return true;
                if (!c.hasBase) break;
                cur = c.base;
            }
        }
        // a C++ NativeClass instance (Matrix, Socket, ...): match its own type name
        return classNameSatisfies(o.typeName(), typeName);
    }
    return annotationTypeName(o.kind()).empty() && o.typeName() == typeName;   // range, Slice, Ellipsis, ...
}

// Render an annotation for a message or `inspect`: "" for none, "T" for a single type, "[T1, T2]" for
// a union. The single-vs-bracket split keeps pre-union output byte-identical (a 1-name list renders
// exactly as the bare name it used to be).
inline std::string renderAnnotation(const ast::AnnList& ann) {
    if (ann.empty()) return "";
    if (ann.size() == 1) return ann[0];
    std::string s = "[";
    for (std::size_t i = 0; i < ann.size(); ++i) { if (i) s += ", "; s += ann[i]; }
    return s + "]";
}

// Does `value` satisfy the (possibly union) annotation `ann`? The SINGLE SOURCE OF TRUTH for annotation
// checking, used by both the runtime arg-binder and (later) the inliner's emitted check. Empty = accepts
// anything; a union is satisfied if the value matches ANY member (each via the inheritance-aware
// typeMatches).
inline bool annotationSatisfied(KiritoVM& vm, Handle value, const ast::AnnList& ann) {
    if (ann.empty()) return true;
    for (const auto& t : ann)
        if (typeMatches(vm, value, t)) return true;
    return false;
}

// Is `h` the built-in StopIteration sentinel a generator's _next_ raises to signal exhaustion? Accepts
// an instance of the StopIteration class (the normal form, `throw StopIteration()`) and, leniently, the
// class value itself (`throw StopIteration`).
inline bool isStopIteration(KiritoVM& vm, Handle h) {
    if (h.generation == 0) return false;   // the reserved null Handle{} (e.g. a native KiritoError's
                                           // value) is not a StopIteration — and must not be deref'd.
    Handle sc = vm.stopIterationClass();
    if (sc.generation == 0) return false;  // sentinel class not registered yet (pre-init; never in practice)
    const Object& o = vm.arena().deref(h);
    // Match by IDENTITY against the one built-in StopIteration class: `throw StopIteration` (the class
    // value itself) or `throw StopIteration()` / a subclass instance (its chain contains the sentinel).
    // A same-named class from another module (`module:StopIteration`) is a DIFFERENT object, so it can
    // never silently end iteration — the collision an earlier name-based check would have allowed.
    if (o.kind() == ValueKind::Class) return h == sc;
    return isInstanceOf(vm, h, sc);
}

// Eagerly pull a LazyIterator to a vector, rooting each produced element in `elemRoots` and keeping the
// iterator's own held handles (its function / source iterators / user iterator) rooted across every
// allocating next(). The single lazy->eager bridge: rootedIterate and each native lazy type's eager
// iterate() go through here, so an eager consumer of a lazy source "just works". At most `limit` elements
// are pulled, for a consumer that can tell from those that it needs no more.
inline std::vector<Handle> drainLazy(KiritoVM& vm, LazyIterator& it, RootScope& elemRoots, std::size_t limit) {
    std::vector<Handle> out;
    while (out.size() < limit) {
        LazyRootScope held(vm, it);
        auto n = it.next(vm);
        if (!n) break;
        elemRoots.add(*n);
        out.push_back(*n);
    }
    return out;
}

// Resolve a type argument (for `isinstance` and typed `catch`) to a type name: a Class -> its name,
// a String -> its text, a built-in type constructor (the NativeFunctions named Integer/Float/String/
// Bool/Bytes/List/Set/Dict) -> that name. Returns "" if the value can't act as a type. This is what
// lets `isinstance(1, Integer)` and `catch String` work, not just the String-name forms.
inline std::string resolveTypeName(KiritoVM& vm, Handle typeH) {
    const Object& t = vm.arena().deref(typeH);
    if (t.kind() == ValueKind::Class) return static_cast<const ClassValue&>(t).name;
    if (t.kind() == ValueKind::String) return static_cast<const StrVal&>(t).value();
    if (t.kind() == ValueKind::NativeFunction) {
        const std::string& n = static_cast<const NativeFunction&>(t).name();
        if (n == "Integer" || n == "Float" || n == "String" || n == "Bool" ||
            n == "Bytes" || n == "List" || n == "Set" || n == "Dict")
            return n;
    }
    return "";
}

// The type names a value of the core or the native modules can have, plus "Number" (Integer or Float). A NativeClass
// added later must add its kTypeName here, or a String type query naming it would be refused as unknown.
inline bool isBuiltinTypeName(std::string_view name) {
    static constexpr std::string_view kNames[] = {
        "None", "Bool", "Integer", "Float", "Number", "String", "Bytes", "List", "Set", "Dict", "Function", "Module",
        "Class", "Slice", "Ellipsis", "Super", "range", "iterator", "map", "filter", "zip", "enumerate", "Environment",
        "Barrier", "BigInt", "BytesIO", "Complex", "ComplexMatrix", "DateTime", "Event", "File", "Lock", "Match",
        "Matrix", "NoGradContext", "Queue", "Random", "Regex", "RegexCache", "Response", "Semaphore", "Session",
        "Socket", "StdStream", "Task", "Tensor", "TensorGradFlag"};
    return std::find(std::begin(kNames), std::end(kNames), name) != std::end(kNames);
}

// A String type query (isinstance, typed catch) must name something that can exist: a built-in or native type, or a
// class defined so far (bare or `module:Class`). A typo would otherwise never match, silently: a dead handler.
inline void requireKnownTypeName(KiritoVM& vm, Handle typeH, const char* where) {
    const Object& t = vm.arena().deref(typeH);
    if (t.kind() != ValueKind::String) return;
    const std::string& name = static_cast<const StrVal&>(t).value();
    if (isBuiltinTypeName(name) || vm.findClassFuzzy(name)) return;
    throw KiritoError("unknown type '" + name + "' in " + where + " (name a built-in type or a class that exists)");
}

// Is `typeH` a usable type spec — a class value, a built-in type constructor, or a type-name String?
// isinstance's second argument AND a typed `catch` clause share this predicate, so a non-type (the
// None literal, an Integer, an instance) is rejected with a clear error at BOTH sites rather than
// silently "never matching" (which would hide a never-firing catch handler).
inline bool isValidTypeSpec(KiritoVM& vm, Handle typeH) {
    return vm.arena().deref(typeH).kind() == ValueKind::Class || !resolveTypeName(vm, typeH).empty();
}

inline Handle KiFunction::call(KiritoVM& vm, std::span<const Handle> args) {
    return callFull(vm, args, {});
}

inline Handle KiFunction::callFull(KiritoVM& vm, std::span<const Handle> positional,
                                   std::span<const NamedArg> named, std::size_t hiddenLeading) {
    CallGuard depth(vm);  // bound native-stack recursion -> catchable error, not a crash
    // While this body runs, the "current chunk" is THIS function's defining file, so any closures it
    // creates at runtime (e.g. functools.partial's returned function) inherit the right source file
    // for error attribution — not whatever script happened to call us.
    std::optional<KiritoVM::ChunkFileScope> chunkScope;
    if (!sourceFile.empty()) {
        if (sourceFileIdx == UINT32_MAX) {   // intern once per KiFunction, then O(1) each call (A2)
            sourceFileIdx = vm.internChunkName(sourceFile);
            moduleNameIdx = vm.internChunkName(moduleName);
        }
        chunkScope.emplace(vm, sourceFileIdx, moduleNameIdx);
    }
    const auto& params = def_->params;
    RootScope rs(vm);
    Handle scope = rs.add(vm.newScope(closure_));
    auto& env = static_cast<EnvValue&>(vm.arena().deref(scope));
    env.reserve(params.size());

    // Fast path: the overwhelmingly common call shape — only positional args, exact arity, no
    // type annotations to check. Bind straight into the scope with no temporaries.
    if (!def_->fastBindable.has_value()) {
        bool simple = def_->returnAnnotation.empty();
        for (const auto& p : params)
            if (!p.annotation.empty()) { simple = false; break; }
        def_->fastBindable = simple;  // memoize the per-def annotation check (def_ field is mutable)
    }
    // Attribute an error escaping the body to this function's defining chunk (file or frozen
    // module) — the body's spans refer to that source, not to whichever script called it.
    auto attributed = [this](auto&& run) -> Handle {
        try {
            return run();
        } catch (KiritoError& e) {
            if (e.file.empty() && !sourceFile.empty()) e.file = sourceFile;
            throw;
        } catch (KiritoThrow& t) {
            if (t.file.empty() && !sourceFile.empty()) t.file = sourceFile;
            throw;
        }
    };

    // Compile (once) and execute the body on the bytecode engine — the sole execution path.
    auto runBody = [&](Handle bodyScope, std::span<const Handle> paramValues) -> Handle {
        return runBytecodeBody(vm, bodyScope, def_->body, hasOwner ? ownerClass : Handle{}, hasOwner,
                               /*isFunction=*/true, def_->name.empty() ? "<function>" : def_->name, def_,
                               paramValues);
    };

    if (named.empty() && positional.size() == params.size() && *def_->fastBindable) {
        for (std::size_t i = 0; i < params.size(); ++i) env.define(vm.arena(), params[i].name, positional[i]);
        return attributed([&] { return runBody(scope, positional); });
    }

    std::vector<bool> bound(params.size(), false);
    std::vector<Handle> values(params.size());

    if (positional.size() > params.size()) {
        // Subtract the implicit leading args (a method's/constructor's `self`) so the reported counts
        // match the user's call site; name the callee instead of a bare "function" (A09-3).
        std::size_t declared = params.size() - std::min(hiddenLeading, params.size());
        std::size_t given = positional.size() - std::min(hiddenLeading, positional.size());
        std::string who = def_->name.empty() ? "function" : "'" + def_->name + "'";
        throw KiritoError(who + " takes " + std::to_string(declared) + " positional argument(s) but " +
                          std::to_string(given) + " were given");
    }
    for (std::size_t i = 0; i < positional.size(); ++i) { values[i] = positional[i]; bound[i] = true; }

    // named args: match each to a parameter by name
    for (const auto& na : named) {
        std::size_t idx = params.size();
        for (std::size_t i = 0; i < params.size(); ++i)
            if (params[i].name == na.name) { idx = i; break; }
        if (idx == params.size())
            throw KiritoError("function got an unexpected keyword argument '" + na.name + "'");
        if (bound[idx])
            throw KiritoError("function got multiple values for argument '" + na.name + "'");
        values[idx] = na.value;
        bound[idx] = true;
    }

    // fill defaults / report missing, then enforce annotations
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (!bound[i]) {
            if (params[i].defaultValue) {
                // defaults evaluate in the call scope (closure-visible), once per call
                values[i] = rs.add(attributed([&] { return runBytecodeExpr(vm, scope, *params[i].defaultValue); }));
            } else {
                throw KiritoError("function missing required argument '" + params[i].name + "'");
            }
        }
        if (!annotationSatisfied(vm, values[i], params[i].annotation)) {
            const auto& ann = params[i].annotation;
            std::string mustBe = ann.size() == 1 ? ann[0] : "one of " + renderAnnotation(ann);
            throw KiritoError("argument '" + params[i].name + "' must be " + mustBe +
                              ", got " + vm.arena().deref(values[i]).typeName());
        }
        env.define(vm.arena(), params[i].name, values[i]);
    }

    Handle result = attributed([&] { return runBody(scope, values); });

    // enforce the return annotation
    if (!annotationSatisfied(vm, result, def_->returnAnnotation)) {
        const auto& ann = def_->returnAnnotation;
        std::string mustBe = ann.size() == 1 ? ann[0] : "one of " + renderAnnotation(ann);
        throw KiritoError("function must return " + mustBe + ", got " +
                          vm.arena().deref(result).typeName());
    }
    return result;
}

// --- operation semantics (the single source of truth, used by the bytecode VM) ----------------
//
// These free functions are the single source of truth for operator/call/member dispatch; the
// BytecodeVM's opcode handlers call them and add only their own span-tagging.

// True if `value` is an instance of class `typeH` (walking the base chain). Only user-defined
// InstanceValues carry a class handle; native C++ objects report ValueKind::Instance too, so a
// dynamic_cast tells them apart.
inline bool isInstanceOf(KiritoVM& vm, Handle value, Handle typeH) {
    if (vm.arena().deref(typeH).kind() == ValueKind::Class) {
        const Object& v = vm.arena().deref(value);
        const auto* inst = dynamic_cast<const InstanceValue*>(&v);
        if (!inst) return false;
        Handle cur = inst->cls;
        while (true) {
            if (cur == typeH) return true;
            const auto& c = static_cast<const ClassValue&>(vm.arena().deref(cur));
            if (!c.hasBase) return false;
            cur = c.base;
        }
    }
    // Not a user class: a built-in type constructor or a type-name String (catch Integer / catch
    // String / catch "RuntimeError"-style names) — match by name (kind names + NativeClass typeName).
    std::string name = resolveTypeName(vm, typeH);
    return !name.empty() && typeMatches(vm, value, name);
}

// True if class `subH` is `superH` or descends from it (walking the base chain). Both handles must
// name user classes.
inline bool classIsSubclassOf(KiritoVM& vm, Handle subH, Handle superH) {
    Handle cur = subH;
    while (true) {
        if (cur == superH) return true;
        const auto& c = static_cast<const ClassValue&>(vm.arena().deref(cur));
        if (!c.hasBase) return false;
        cur = c.base;
    }
}

// A private member (_name, no trailing underscore) may only be touched from within a method whose
// class is in the receiver's class chain — privacy is per class *chain*, not per defining class, so
// a subclass method may read a base instance's private and vice versa (CLAUDE.md). currentClass/
// hasCurrentClass describe the method currently executing; access is allowed when the running
// method's class and the receiver's class are related by inheritance in EITHER direction.
inline void checkPrivateAccess(KiritoVM& vm, Handle obj, const std::string& name, Handle currentClass,
                               bool hasCurrentClass, SourceSpan span) {
    if (!isPrivateName(name)) return;
    const auto* inst = dynamic_cast<const InstanceValue*>(&vm.arena().deref(obj));
    if (!inst) return;  // user classes only
    if (hasCurrentClass && vm.arena().deref(currentClass).kind() == ValueKind::Class) {
        Handle objClass = inst->cls;
        if (classIsSubclassOf(vm, objClass, currentClass) ||
            classIsSubclassOf(vm, currentClass, objClass))
            return;
    }
    throw KiritoError("cannot access private member '" + name + "' of '" +
                      vm.arena().deref(obj).typeName() + "' outside its class", span);
}

inline Handle applyUnaryOp(KiritoVM& vm, UnOp op, Handle operand) {
    if (op == UnOp::Not) {
        // An instance may override `not` via _not_; otherwise negate truthiness. Like `_neg_` (and
        // unlike `_bool_`), `_not_`'s return value is NOT coerced to a Bool — `not <instance>` yields
        // the raw _not_ result (a documented, tested behaviour: r7_types.ki "returns the raw value").
        Object& o = vm.arena().deref(operand);
        if (o.kind() == ValueKind::Instance && dynamic_cast<InstanceValue*>(&o) &&
            static_cast<InstanceValue&>(o).findMethod(vm.arena(), "_not_"))
            return o.unary(vm, op, operand);
        return vm.makeBool(!vm.arena().deref(operand).truthy());
    }
    return vm.arena().deref(operand).unary(vm, op, operand);
}

inline Handle applyBinaryOp(KiritoVM& vm, BinOp op, Handle lhs, Handle rhs) {
    // Fast path: numeric arithmetic/ordering (Integer/Float, any mix) goes straight to the shared
    // numericBinary primitives, skipping the Eq/Ne/In branch checks and the virtual binary() call on
    // the hottest operator path. Exactly equivalent — IntVal/FloatVal::binary delegate here anyway,
    // with identical wraparound / true-division `/` / throw-on-zero-divisor / exact-compare semantics.
    // Eq/Ne (exact structural) and In/NotIn keep their dedicated handling; `Integer * sequence` is
    // naturally excluded since a sequence operand is non-numeric.
    if (op != BinOp::Eq && op != BinOp::Ne && op != BinOp::In && op != BinOp::NotIn) {
        const Object& l = vm.arena().deref(lhs);
        if (isNumeric(l) && isNumeric(vm.arena().deref(rhs))) return numericBinary(vm, op, lhs, rhs);
    }
    // Equality never throws on a type mismatch (1 == "x" is False); it uses structural equals, unless
    // a user class overrides it. Ordering/arithmetic dispatch through binary(); in/not in via contains.
    if (op == BinOp::Eq || op == BinOp::Ne) {
        Object& l = vm.arena().deref(lhs);
        if (l.kind() == ValueKind::Instance) {
            if (auto* inst = dynamic_cast<InstanceValue*>(&l)) {
                if (inst->findMethod(vm.arena(), binOpMethod(op)))
                    return l.binary(vm, op, lhs, rhs);
                if (op == BinOp::Ne && inst->findMethod(vm.arena(), "_eq_")) {
                    Handle eqr = l.binary(vm, BinOp::Eq, lhs, rhs);
                    return vm.makeBool(!vm.arena().deref(eqr).truthy());
                }
            }
        }
        // Reflected: the LEFT operand is not an instance but the RIGHT is (`5 != c`). Prefer the
        // RIGHT instance's own `_ne_`/`_eq_` so it is symmetric with `c != 5`, instead of silently
        // falling through to structural equality (which ignores a standalone `_ne_`). ==/!= are
        // symmetric, so the operand order can be swapped.
        if (l.kind() != ValueKind::Instance) {
            Object& r = vm.arena().deref(rhs);
            if (auto* rinst = dynamic_cast<InstanceValue*>(&r)) {
                if (rinst->findMethod(vm.arena(), binOpMethod(op)))
                    return r.binary(vm, op, rhs, lhs);
                if (op == BinOp::Ne && rinst->findMethod(vm.arena(), "_eq_")) {
                    Handle eqr = r.binary(vm, BinOp::Eq, rhs, lhs);
                    return vm.makeBool(!vm.arena().deref(eqr).truthy());
                }
            }
        }
        bool eq = kiEquals(vm, lhs, rhs);
        return vm.makeBool(op == BinOp::Eq ? eq : !eq);
    }
    if (op == BinOp::In || op == BinOp::NotIn) {
        bool c = vm.arena().deref(rhs).contains(vm, lhs);
        return vm.makeBool(op == BinOp::In ? c : !c);
    }
    // NOTE: arithmetic/ordering operators deliberately do NOT reflect onto a right-hand object
    // (`3 * v` throws even if `v` defines `_mul_` — the object must be on the left). This is a
    // documented invariant (tools/tests/scripts/r11_docinvariants.ki) — Kirito has no `_radd_`-style
    // reflected dunder, so a correct reflection is impossible for the non-commutative ops. Only
    // ==/!= are symmetric (handled above).
    return vm.arena().deref(lhs).binary(vm, op, lhs, rhs);
}

// Dispatch a call with already-evaluated positional + named arguments to any callable: a Kirito
// function, a class (instantiation forwards kwargs to _init_), a native function (signatured/kwarg/
// exact-arity), or an instance (_call_). The caller wraps this with its own location tag.
inline Handle applyCall(KiritoVM& vm, Handle callee, std::span<const Handle> positional,
                        std::span<const NamedArg> named, std::size_t hiddenLeading) {
    Object& c = vm.arena().deref(callee);
    const ValueKind k = c.kind();   // hoisted: this is the hot call path, kind() is virtual
    if (named.empty()) {
        if (k == ValueKind::Function)
            return static_cast<KiFunction&>(c).callFull(vm, positional, {}, hiddenLeading);
        if (k == ValueKind::NativeFunction && static_cast<NativeFunction&>(c).hasSignature() &&
            positional.size() != static_cast<NativeFunction&>(c).params().size()) {
            auto& nf = static_cast<NativeFunction&>(c);
            RootScope rs(vm);
            std::vector<Handle> bound = nf.bindArgs(positional, {});
            for (Handle h : bound) rs.add(h);
            return nf.call(vm, bound);
        }
        return c.call(vm, positional);
    }
    if (k == ValueKind::Function)
        return static_cast<KiFunction&>(c).callFull(vm, positional, named, hiddenLeading);
    if (k == ValueKind::Class)
        return static_cast<ClassValue&>(c).callFull(vm, positional, named);
    if (k == ValueKind::NativeFunction && static_cast<NativeFunction&>(c).acceptsKwargs())
        return static_cast<NativeFunction&>(c).callKw(vm, positional, named);
    if (k == ValueKind::NativeFunction && static_cast<NativeFunction&>(c).hasSignature()) {
        auto& nf = static_cast<NativeFunction&>(c);
        RootScope rs(vm);
        std::vector<Handle> bound = nf.bindArgs(positional, named);
        for (Handle h : bound) rs.add(h);
        return nf.call(vm, bound);
    }
    if (k == ValueKind::Instance && dynamic_cast<InstanceValue*>(&c))
        return static_cast<InstanceValue&>(c).callKw(vm, positional, named);
    throw KiritoError("this callable does not accept keyword arguments");
}

// Read obj.name with full member semantics: the self._super_() builder (inside a method of an
// inheriting class), the private-access check, then the value protocol's getAttr.
inline Handle evalMemberGet(KiritoVM& vm, Handle obj, const std::string& name, Handle currentClass,
                            bool hasCurrentClass, SourceSpan span) {
    if (name == "_super_" && hasCurrentClass) {
        Object& o = vm.arena().deref(obj);
        if (o.kind() == ValueKind::Instance && dynamic_cast<InstanceValue*>(&o)) {
            const auto& ownerCls = static_cast<const ClassValue&>(vm.arena().deref(currentClass));
            if (!ownerCls.findMethod(vm.arena(), "_super_")) {  // not overridden
                Handle objH = obj, ownerH = currentClass;
                return vm.alloc(std::make_unique<NativeFunction>(
                    "_super_",
                    [objH, ownerH](KiritoVM& v, std::span<const Handle>) -> Handle {
                        const auto& oc = static_cast<const ClassValue&>(v.arena().deref(ownerH));
                        if (!oc.hasBase)
                            throw KiritoError("_super_() called in '" + oc.name +
                                              "', which does not inherit from any class");
                        auto sup = std::make_unique<SuperValue>();
                        sup->instance = objH;
                        sup->startClass = oc.base;
                        return v.alloc(std::move(sup));
                    },
                    std::vector<Handle>{objH, ownerH}));
            }
        }
    }
    checkPrivateAccess(vm, obj, name, currentClass, hasCurrentClass, span);
    return vm.arena().deref(obj).getAttr(vm, obj, name);
}

// The fused method call `obj.name(args)` (the CallMethod opcode). Semantically identical to
// evalMemberGet + applyCall, but for the common case — a public (non-underscore) method on a plain
// instance with no shadowing attribute — it resolves the method and invokes it with the receiver
// prepended, skipping the per-call bound-method allocation makeBoundMethod would perform. Every other
// case (shadowing/callable fields, `_super_`, private/dunder names, non-function class attributes, and
// non-instance receivers such as native types, modules, classes) falls through to the exact
// evalMemberGet + applyCall path, so behavior — privacy, _super_, kwargs, errors, spans — is unchanged.
inline Handle applyMethodCall(KiritoVM& vm, Handle recv, const std::string& name,
                              std::span<const Handle> pos, std::span<const NamedArg> named,
                              Handle currentClass, bool hasCurrentClass, SourceSpan span) {
    Object& o = vm.arena().deref(recv);
    // Only a genuine user InstanceValue (not a native class, which also reports ValueKind::Instance)
    // takes the fast path — the dynamic_cast mirrors evalMemberGet's own guard.
    InstanceValue* instp = (o.kind() == ValueKind::Instance) ? dynamic_cast<InstanceValue*>(&o) : nullptr;
    if (instp && !name.empty() && name.front() != '_') {
        InstanceValue& inst = *instp;
        if (inst.attrs.find(name) == inst.attrs.end()) {          // no shadowing field
            if (const Handle* method = inst.findMethod(vm.arena(), name)) {
                ValueKind mk = vm.arena().deref(*method).kind();
                if (mk == ValueKind::Function || mk == ValueKind::NativeFunction) {
                    RootScope rs(vm);
                    std::vector<Handle> full;
                    full.reserve(pos.size() + 1);
                    full.push_back(recv);
                    for (Handle a : pos) full.push_back(a);
                    for (Handle h : full) rs.add(h);
                    return applyCall(vm, *method, full, named, /*hiddenLeading=*/1);
                }
            }
        }
    }
    Handle callable = evalMemberGet(vm, recv, name, currentClass, hasCurrentClass, span);
    RootScope rs(vm); rs.add(callable);
    return applyCall(vm, callable, pos, named);
}

// Canonical type+value key for switch dispatch. Only hashable scalar kinds can label a case or be
// matched; other types yield nullopt (they only reach `default`). Matching is exact by type AND
// value, so `case 1` and `case 1.0` differ. Used by SwitchDispatch (to key the subject) and by the
// compiler's constant-label folding (to key each `case` value at compile time).
inline std::optional<std::string> scalarSwitchKey(KiritoVM& vm, Handle h) {
    const Object& o = vm.arena().deref(h);
    switch (o.kind()) {
        case ValueKind::None: { return std::string("N"); } break;
        case ValueKind::Bool: { return std::string("B") + (static_cast<const BoolVal&>(o).value() ? "1" : "0"); } break;
        case ValueKind::Integer: { return "I" + std::to_string(static_cast<const IntVal&>(o).value()); } break;
        case ValueKind::Float: {
            double d = static_cast<const FloatVal&>(o).value();
            if (std::isnan(d)) return std::nullopt;            // NaN != NaN: matches no case (-> default)
            if (d == 0.0) d = 0.0;                             // 0.0 == -0.0: same key
            return "F" + floatToRoundtrip(d);                  // EXACT key (not 6-digit to_string), agrees with ==
        } break;
        case ValueKind::String: { return "S" + static_cast<const StrVal&>(o).value(); } break;
        default: { return std::nullopt; } break;
    }
}

// --- VM entry point & lifetime ---------------------------------------------------------------

// --- module / extension API ------------------------------------------------------------------

inline void KiritoVM::registerModule(std::string name, ModuleFactory factory) {
    moduleFactories_[std::move(name)] = std::move(factory);
}

template <class T>
void KiritoVM::install() {
    nativeModules_.push_back(std::make_unique<T>());
    NativeModule* mod = nativeModules_.back().get();
    registerModule(mod->name(), [mod](KiritoVM& vm) -> Handle {
        Handle h = vm.alloc(std::make_unique<ModuleValue>(mod->name()));
        RootScope rs(vm);  // keep the module alive while setup() allocates members (which may GC)
        rs.add(h);
        ModuleBuilder builder(vm, h, static_cast<ModuleValue&>(vm.arena().deref(h)));
        // No GC while a module installs itself. A member's DEFAULTS are written as arguments at the
        // call site — `m.fn("socket", {{"family", "String", vm.makeString("inet")}, {"type",
        // "String", vm.makeString("stream")}}, …)` — so they are unrooted temporaries until the
        // NativeFunction that traces them exists: allocating the second collects the first, and the
        // module ships a member whose default is a dangling handle (fires only when a caller omits
        // that argument). Rooting them inside ModuleBuilder::fn is TOO LATE — the damage is done
        // while the argument list is still being evaluated. Pausing here fixes every module and
        // every default at once, instead of asking dozens of call sites to remember. setup() runs
        // once per module and allocates a bounded amount, so nothing needs collecting during it.
        // This is reachable: install<T>() registers a FACTORY, so setup() runs lazily on first
        // import — long after an embedder may have set an aggressive threshold. (v1.15 A19-1.)
        GcPauseScope noGc(vm);
        mod->setup(builder);
        return h;
    });
}

// The ONE rule for whether a module's top-level binding is a public export, shared by both loaders
// (frozen-source AND .ki-file — they used to diverge, A02-2). A binding is hidden when it is:
//   - a **private** name (single leading `_`, no trailing `_`) — a module-private, not an export;
//   - a compiler-generated hidden temporary (`$with0`/`$exc0`) — which would otherwise leak into
//     inspect() and pin a top-level `with`'s context manager for the module's whole lifetime;
//   - the per-file injected env (`arglist`/`argmain`).
// `$` names are unwritable/unreadable from Kirito (the lexer rejects `$`), so filtering them breaks no
// code. Dunder names (`_x_`) are NOT private (trailing `_`), so they still export.
inline bool moduleExportBase(const std::string& k) {
    if (k.empty() || k.front() == '$' || k == "arglist" || k == "argmain") return false;
    if (k.front() == '_' && k.back() != '_') return false;   // a single-leading-underscore private name
    return true;
}

inline void KiritoVM::registerSourceModule(std::string name, std::string_view source) {
    // A frozen module: the Kirito `source` is compiled and run in a fresh module scope on first
    // import, and its top-level bindings become the module's members. Cached like any module.
    std::string src(source);
    std::string modName = name;
    registerModule(std::move(name), [src, modName](KiritoVM& vm) -> Handle {
        try {
            Handle scope = vm.newModuleScope(/*isMain=*/false);  // a frozen module is imported -> argmain False, arglist empty (matches .ki-file imports)
            RootScope guard(vm);
            guard.add(scope);
            KiritoVM::ChunkFileScope chunkScope(vm, vm.internChunkName("<" + modName + ">"));  // frozen-chunk attribution
            Lexer lex(src);
            auto toks = lex.tokenize();
            auto prog = std::make_unique<ast::Program>(Parser(std::move(toks), lex.source()).parseProgram());
            const ast::Program& program = *prog;
            vm.retainChunk(std::move(prog));
            Resolver(vm).resolve(program, scope, /*indexTopLevel=*/true);  // compile-time name resolution
            runBytecodeBody(vm, scope, program.stmts, Handle{}, /*hasOwner=*/false, /*isFunction=*/false);
            auto mod = std::make_unique<ModuleValue>(modName);
            for (const auto& [k, v] : static_cast<EnvValue&>(vm.arena().deref(scope)).locals())
                // moduleExportBase now hides private (`_`) names too — one rule for both loaders (A02-2).
                if (moduleExportBase(k) && v != vm.undefined())
                    mod->members[k] = v;
            return vm.alloc(std::move(mod));
        } catch (KiritoError& e) {
            // Attribute diagnostics to the frozen module, not the importing script (whose line
            // numbers would otherwise be combined with this chunk's positions).
            if (e.file.empty()) e.file = "<" + modName + ">";
            throw;
        } catch (KiritoThrow& t) {
            if (t.file.empty()) t.file = "<" + modName + ">";
            throw;
        }
    });
}

inline Handle KiritoVM::importModule(const std::string& name) {
    auto cached = moduleCache_.find(name);
    if (cached != moduleCache_.end()) return cached->second;  // modules are per-VM singletons

    // Circular-import detection. A module's members are published to moduleCache_ only AFTER its body
    // has fully evaluated, so if loading `name` (directly or transitively) asks to import `name`
    // again, the import chain has looped. Throw a clear diagnostic naming the cycle instead of
    // recursing until the native stack or the call-depth guard blows.
    auto cycleError = [&](const std::string& dup) {
        std::string chain;
        for (const auto& m : importStack_) chain += m + " -> ";
        return KiritoError("circular import detected: " + chain + dup);
    };
    if (importing_.count(name)) throw cycleError(name);

    // Bound the import-nesting DEPTH. importStack_ holds only the current in-progress chain (LoadGuard
    // pops on return), so a wide import graph never trips this; only an unbounded deep chain
    // (a imports b imports c ...) does, which would otherwise recurse importModule -> run -> import
    // until the native stack overflows (an uncatchable segfault). 500 is far beyond any real graph.
    if (importStack_.size() >= 500)
        throw KiritoError("maximum import nesting depth exceeded (deeply chained imports)");

    // RAII: mark `name` (and, for a .ki file, its resolved path) in-progress for the duration of the
    // load; always unwound on return/throw so a failed import never poisons a later one. References
    // are passed in so the local type needs no access to KiritoVM's private members.
    struct LoadGuard {
        fum::unordered_set<std::string>& importing;
        std::vector<std::string>& stack;
        std::vector<std::string> marked;
        LoadGuard(fum::unordered_set<std::string>& imp, std::vector<std::string>& st, const std::string& n)
            : importing(imp), stack(st) { stack.push_back(n); mark(n); }
        void mark(const std::string& k) { if (importing.insert(k).second) marked.push_back(k); }
        ~LoadGuard() { for (const auto& k : marked) importing.erase(k); stack.pop_back(); }
    } loadGuard(importing_, importStack_, name);

    auto factory = moduleFactories_.find(name);
    if (factory != moduleFactories_.end()) {
        Handle h = factory->second(*this);
        moduleCache_[name] = h;
        return h;
    }
    // Otherwise search the library paths for <name>.ki and load it as a module: the file's
    // top-level bindings become the module's members. The file is lexed+parsed+evaluated at most
    // once per VM — deduplicated by resolved absolute path, so the same file reached via different
    // module names (or repeated imports) reuses the one already-built module.
    // The name may be given with or without the `.ki` extension: import("io") and import("io.ki")
    // both resolve the file `io.ki` (a leading-or-trailing extension isn't doubled).
    std::string fileBase = name;
    if (fileBase.size() >= 3 && fileBase.compare(fileBase.size() - 3, 3, ".ki") == 0)
        fileBase = fileBase.substr(0, fileBase.size() - 3);
    for (const auto& dir : libPaths_) {
        std::filesystem::path path = std::filesystem::path(dir) / (fileBase + ".ki");
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || std::filesystem::is_directory(path, ec)) continue;
        std::filesystem::path canon = std::filesystem::weakly_canonical(path, ec);
        std::string key = ec ? path.string() : canon.string();
        if (auto it = pathCache_.find(key); it != pathCache_.end()) {
            moduleCache_[name] = it->second;  // same file already loaded under another name
            return it->second;
        }
        // The same file reached mid-load under a different module name is still a cycle.
        if (importing_.count(key)) throw cycleError(key);
        loadGuard.mark(key);
        requireStackForSource();
        std::ifstream in(path);
        std::stringstream buf;
        buf << in.rdbuf();
        Handle scope = newModuleScope(/*isMain=*/false);  // imported -> argmain is False
        try {
            RootScope guard(*this);
            guard.add(scope);
            // functions/classes defined here carry this file (attribution) and this module name
            // (`fileBase` — the clean import name, extension-stripped), so a class becomes `mod:Class`.
            ChunkFileScope chunkScope(*this, internChunkName(path.string()), internChunkName(fileBase));
            Lexer lex(buf.str());
            auto toks = lex.tokenize();
            auto prog = std::make_unique<ast::Program>(
                Parser(std::move(toks), lex.source()).parseProgram());
            const ast::Program& program = *prog;
            retainChunk(std::move(prog));
            programByFile_[path.string()] = &program;  // for parallel.spawn span lookup in workers
            Resolver(*this).resolve(program, scope, /*indexTopLevel=*/true);  // compile-time name resolution
            runBytecodeBody(*this, scope, program.stmts, Handle{}, /*hasOwner=*/false, /*isFunction=*/false);
            auto mod = std::make_unique<ModuleValue>(name);
            for (const auto& [k, v] : static_cast<EnvValue&>(arena_.deref(scope)).locals())
                if (moduleExportBase(k) && v != undefined())  // drop $-hidden temporaries + injected env + unwritten slots
                    mod->members[k] = v;
            Handle h = alloc(std::move(mod));
            moduleCache_[name] = h;
            pathCache_[key] = h;
            return h;
        } catch (KiritoError& e) {
            if (e.file.empty()) e.file = path.string();  // attribute the diagnostic to this module
            throw;
        } catch (KiritoThrow& t) {
            if (t.file.empty()) t.file = path.string();  // ditto for an uncaught `throw` at import
            throw;
        }
    }
    throw KiritoError("no module named '" + name + "'");
}

// --- introspection (`inspect` builtin) -------------------------------------------------------

// Render a function's signature from its AST: name(p1: T1, p2 = default, ...) -> Ret. Annotations
// and defaults are shown when present; `Any`/none are simply omitted.
inline std::string inspectSignature(const std::string& name, const ast::FunctionExpr& def) {
    std::string out = name + "(";
    for (std::size_t i = 0; i < def.params.size(); ++i) {
        if (i) out += ", ";
        out += def.params[i].name;
        if (!def.params[i].annotation.empty()) out += ": " + renderAnnotation(def.params[i].annotation);
        if (def.params[i].defaultValue) out += " = ...";
    }
    out += ")";
    if (!def.returnAnnotation.empty()) out += " -> " + renderAnnotation(def.returnAnnotation);
    return out;
}

// Render a native function's declared signature: name(p: T, q = <default>, ...) -> Ret. Defaults are
// shown as their actual value (the VM is on hand to stringify them).
inline std::string inspectNativeSignature(KiritoVM& vm, const std::string& name, const NativeFunction& nf) {
    std::string out = name + "(";
    const auto& ps = nf.params();
    for (std::size_t i = 0; i < ps.size(); ++i) {
        if (i) out += ", ";
        out += ps[i].name;
        if (!ps[i].annotation.empty()) out += ": " + ps[i].annotation;
        if (ps[i].hasDefault) {
            const Object& d = vm.arena().deref(ps[i].defaultValue);
            // Quote String defaults so they read unambiguously (mode = "r", not mode = r).
            out += " = " + (d.kind() == ValueKind::String ? "\"" + vm.stringify(ps[i].defaultValue) + "\""
                                                          : vm.stringify(ps[i].defaultValue));
        }
    }
    out += ")";
    if (!nf.returnType().empty()) out += " -> " + nf.returnType();
    return out;
}

// Human-readable introspection of any value: lists public methods/attributes (with signatures and
// type annotations where declared) for classes, instances, modules, and functions. Returns a String.
inline std::string inspectValue(KiritoVM& vm, Handle h) {
    const Object& o = vm.arena().deref(h);
    auto sortedKeys = [](const auto& m) {   // generic: works for both the AttrMap and the default map
        std::vector<std::string> keys;
        for (const auto& [k, v] : m) keys.push_back(k);
        std::sort(keys.begin(), keys.end());
        return keys;
    };
    // Describe one member: a function shows its signature; anything else shows its type.
    auto describe = [&](const std::string& key, Handle mh, const char* indent) -> std::string {
        const Object& m = vm.arena().deref(mh);
        if (m.kind() == ValueKind::Function)
            return std::string(indent) + inspectSignature(key, static_cast<const KiFunction&>(m).def()) + "\n";
        if (m.kind() == ValueKind::NativeFunction) {
            const auto& nf = static_cast<const NativeFunction&>(m);
            if (nf.hasSignature())
                return std::string(indent) + inspectNativeSignature(vm, key, nf) + "  [native]\n";
            return std::string(indent) + key + "(...)  [native]\n";
        }
        return std::string(indent) + key + ": " + m.typeName() + "\n";
    };

    switch (o.kind()) {
        case ValueKind::Class: {
            const auto& c = static_cast<const ClassValue&>(o);
            std::string out = "class " + c.name;
            if (c.hasBase) out += "(" + vm.arena().deref(c.base).typeName() + ")";
            out += ":\n";
            // Walk the class + base chain, collecting the most-derived definition of each method.
            std::vector<std::pair<std::string, Handle>> chain;
            const ClassValue* cur = &c;
            fum::unordered_map<std::string, Handle> seen;
            while (true) {
                for (const auto& [k, v] : cur->methods)
                    if (!isPrivateName(k) && seen.find(k) == seen.end()) seen[k] = v;
                if (!cur->hasBase) break;
                cur = &static_cast<const ClassValue&>(vm.arena().deref(cur->base));
            }
            if (seen.empty()) return out + "  (no public methods)";
            std::string methods;
            for (const std::string& k : sortedKeys(seen)) methods += describe(k, seen[k], "  ");
            return out + methods.substr(0, methods.size() - 1);  // drop trailing newline
        } break;
        case ValueKind::Instance: {
            // A C++-authored NativeClass (Matrix, Random, File, …) also reports ValueKind::Instance
            // but is NOT an InstanceValue, so only treat genuine user-class instances as one;
            // anything else is described generically (never blindly downcast — that would read
            // garbage and crash).
            const auto* instp = dynamic_cast<const InstanceValue*>(&o);
            if (!instp) {
                // A native object: list the members it declares for introspection.
                std::vector<std::string> mem = o.inspectMembers();
                if (mem.empty()) return o.typeName() + " value";
                std::sort(mem.begin(), mem.end());
                std::string out = o.typeName() + " object:\n";
                for (const std::string& line : mem) out += "  " + line + "\n";
                return out.substr(0, out.size() - 1);
            }
            const auto& inst = *instp;
            std::string out = inst.className + " instance:\n";
            std::string attrs;
            for (const std::string& k : sortedKeys(inst.attrs))
                if (!isPrivateName(k)) attrs += describe(k, inst.attrs.at(k), "  attr ");
            // methods come from the class
            const auto& c = static_cast<const ClassValue&>(vm.arena().deref(inst.cls));
            fum::unordered_map<std::string, Handle> seen;
            const ClassValue* cur = &c;
            while (true) {
                for (const auto& [k, v] : cur->methods)
                    if (!isPrivateName(k) && seen.find(k) == seen.end()) seen[k] = v;
                if (!cur->hasBase) break;
                cur = &static_cast<const ClassValue&>(vm.arena().deref(cur->base));
            }
            std::string methods;
            for (const std::string& k : sortedKeys(seen)) methods += describe(k, seen[k], "  ");
            std::string body = attrs + methods;
            if (body.empty()) return out + "  (no public members)";
            return out + body.substr(0, body.size() - 1);
        } break;
        case ValueKind::Module: {
            const auto& mod = static_cast<const ModuleValue&>(o);
            std::string out = "module " + mod.name() + ":\n";
            std::string body;
            for (const std::string& k : sortedKeys(mod.members))
                // hide private members (single leading underscore, no trailing one — e.g. tensor's
                // grad-mode flag); public dunders like io.__stdout__ stay visible
                if (!(k.size() >= 1 && k.front() == '_' && k.back() != '_'))
                    body += describe(k, mod.members.at(k), "  ");
            if (body.empty()) return out + "  (empty)";
            return out + body.substr(0, body.size() - 1);
        } break;
        case ValueKind::Function: {
            return inspectSignature("function", static_cast<const KiFunction&>(o).def());
        } break;
        case ValueKind::NativeFunction: {
            const auto& nf = static_cast<const NativeFunction&>(o);
            return nf.hasSignature() ? inspectNativeSignature(vm, nf.name(), nf)
                                     : nf.name() + "(...)  [native]";
        } break;
        default: {
            // Built-in types (List/Dict/Set/Bytes/…) that declare members list them; scalars don't.
            std::vector<std::string> mem = o.inspectMembers();
            if (mem.empty()) return o.typeName() + " value";
            std::sort(mem.begin(), mem.end());
            std::string out = o.typeName() + " value:\n";
            for (const std::string& line : mem) out += "  " + line + "\n";
            return out.substr(0, out.size() - 1);
        } break;
    }
}

// Mini format-spec: [[fill]align][sign][#][0][width][,][.precision][type].
// Supports align <^>= , sign +/-/space, zero-pad, width, thousands ',', precision, and types
// b/o/x/X/d/f/e/g/s/% . Returns the formatted String. Throws on a malformed spec.
inline FormatSpec parseFormatSpec(const std::string& spec) {
    FormatSpec fs;
    fs.isEmpty = spec.empty();
    std::size_t i = 0;
    // optional fill+align (fill only valid when an align char follows)
    auto isAlign = [](char c) { return c == '<' || c == '>' || c == '^' || c == '='; };
    if (i + 1 < spec.size() && isAlign(spec[i + 1])) { fs.fill = spec[i]; fs.align = spec[i + 1]; i += 2; }
    else if (i < spec.size() && isAlign(spec[i])) { fs.align = spec[i]; ++i; }
    if (i < spec.size() && (spec[i] == '+' || spec[i] == '-' || spec[i] == ' ')) { fs.sign = spec[i]; fs.hasSign = true; ++i; }
    if (i < spec.size() && spec[i] == '#') { fs.alt = true; ++i; }  // alternate form (base prefix for b/o/x)
    // The '0' flag zero-pads to the width. The '0' fill applies even when an explicit align is
    // given (format(7, ">06d") == "000007"); only an explicit FILL char overrides it. Default align
    // for a bare '0' is sign-aware '='.
    if (i < spec.size() && spec[i] == '0') { fs.zero = true; if (fs.fill == ' ') fs.fill = '0'; if (!fs.align) fs.align = '='; ++i; }
    while (i < spec.size() && spec[i] >= '0' && spec[i] <= '9') {
        fs.width = fs.width * 10 + static_cast<std::size_t>(spec[i] - '0');
        if (fs.width > kMaxRepeat) throw KiritoError("format width too large");
        ++i;
    }
    if (i < spec.size() && spec[i] == ',') { fs.comma = true; ++i; }
    if (i < spec.size() && spec[i] == '.') {
        ++i;
        if (i == spec.size() || spec[i] < '0' || spec[i] > '9') throw KiritoError("invalid format spec '" + spec + "'");
        int64_t prec = 0;  // accumulate wide + bound each step so `int precision` can't overflow (UB)
        while (i < spec.size() && spec[i] >= '0' && spec[i] <= '9') {
            prec = prec * 10 + (spec[i] - '0');
            if (prec > static_cast<int64_t>(kMaxRepeat)) throw KiritoError("format precision too large");
            ++i;
        }
        fs.precision = static_cast<int>(prec);
    }
    if (i < spec.size()) { fs.type = spec[i]; ++i; }
    if (i != spec.size()) throw KiritoError("invalid format spec '" + spec + "'");
    return fs;
}

// Format `value` with a pre-parsed spec. Splitting parse from format is SSOT: f-strings pre-parse the
// (constant) spec at compile time, while the `format` builtin parses its runtime spec — both share this
// one formatter and the one parser above.
inline std::string formatWithSpec(KiritoVM& vm, Handle value, const FormatSpec& fs) {
    const Object& o = vm.arena().deref(value);
    char fill = fs.fill, align = fs.align, sign = fs.sign, type = fs.type;
    bool zero = fs.zero, comma = fs.comma, alt = fs.alt, hasSign = fs.hasSign;
    std::size_t width = fs.width;
    int precision = fs.precision;

    auto groupThousands = [](std::string digits) {
        std::string out;
        int cnt = 0;
        for (auto it = digits.rbegin(); it != digits.rend(); ++it) {
            if (cnt && cnt % 3 == 0) out += ',';
            out += *it; ++cnt;
        }
        std::reverse(out.begin(), out.end());
        return out;
    };

    std::string body, signStr;
    bool numeric = (o.kind() == ValueKind::Integer || o.kind() == ValueKind::Float);

    // An empty presentation type formats by value kind, matching `String()` (the no-type rule):
    // a Float uses general ('g') notation, a Bool stringifies to "True"/"False", an Integer stays
    // decimal, and anything else stringifies. (Without this, an empty-type Float/Bool wrongly fell into
    // the Integer branch below — `format(3.14)` thrown and `format(True)` gave "1".)
    if (type == 0) {
        if (o.kind() == ValueKind::Float) type = 'g';
        else if (o.kind() == ValueKind::Bool) type = 's';
    }
    // Bool is not a number (as for abs, bin, sum): it formats only as text.
    if (o.kind() == ValueKind::Bool && type != 's')
        throw KiritoError("format type '" + std::string(1, type) + "' needs a number, not 'Bool'");
    if (alt && numeric && type != 'b' && type != 'o' && type != 'x' && type != 'X' && type != 's')
        throw KiritoError("format: alternate form '#' needs type b, o, x or X, not '" +
                          std::string(1, type ? type : 'd') + "'");

    if (type == 's' || (type == 0 && !numeric)) {
        // String presentation rejects numeric-only flags instead of silently ignoring them: a sign,
        // the '#' alternate form, sign-aware '=' alignment (also implied by a bare '0'), and ','
        // grouping are all meaningless for a String (matches Python's string format specifier rules).
        if (hasSign) throw KiritoError("format: sign not allowed in string format specifier");
        if (alt) throw KiritoError("format: alternate form '#' not allowed in string format specifier");
        if (align == '=') throw KiritoError("format: '=' alignment not allowed in string format specifier");
        if (comma) throw KiritoError("format: ',' not allowed in string format specifier");
        body = vm.stringify(value);
        if (precision >= 0 && static_cast<std::size_t>(precision) < utf8Length(body)) {
            auto starts = utf8Starts(body);
            body = body.substr(0, starts[precision]);
        }
        if (!zero && align == 0) align = '<';  // strings default to left-align
    } else if (type == 'b' || type == 'o' || type == 'x' || type == 'X' || type == 'd' || type == 0) {
        if (o.kind() != ValueKind::Integer)
            throw KiritoError("format type '" + std::string(1, type ? type : 'd') + "' needs an Integer");
        // Reject specs that an integer presentation cannot honor, rather than silently
        // dropping them: a precision is meaningless for an integer, and ',' grouping needs base 10.
        if (precision >= 0)
            throw KiritoError("format: precision not allowed for integer type '" + std::string(1, type ? type : 'd') + "'");
        int base0 = type == 'b' ? 2 : type == 'o' ? 8 : (type == 'x' || type == 'X') ? 16 : 10;
        if (comma && base0 != 10)
            throw KiritoError("format: ',' not allowed with format type '" + std::string(1, type) + "'");
        int64_t v = static_cast<const IntVal&>(o).value();
        bool neg = v < 0;
        uint64_t u = neg ? 0ull - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
        int base = type == 'b' ? 2 : type == 'o' ? 8 : (type == 'x' || type == 'X') ? 16 : 10;
        const char* alpha = type == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
        std::string digits;
        if (u == 0) digits = "0";
        while (u) { digits += alpha[u % base]; u /= base; }
        std::reverse(digits.begin(), digits.end());
        if (comma && base == 10) digits = groupThousands(digits);
        signStr = neg ? "-" : (sign == '+' ? "+" : sign == ' ' ? " " : "");
        // `#` alternate form prepends the base prefix (after the sign, before any zero-padding:
        // format(255, "#08x") -> "0x0000ff"). Uppercase 'X' uses an uppercase "0X".
        if (alt && base != 10)
            signStr += base == 2 ? "0b" : base == 8 ? "0o" : (type == 'X' ? "0X" : "0x");
        body = digits;
    } else if (type == 'f' || type == 'e' || type == 'g' || type == '%') {
        if (o.kind() != ValueKind::Float && o.kind() != ValueKind::Integer)
            throw KiritoError("format type '" + std::string(1, type) + "' needs a number, not '" + o.typeName() + "'");
        double d = o.kind() == ValueKind::Float ? static_cast<const FloatVal&>(o).value()
                                                : static_cast<double>(static_cast<const IntVal&>(o).value());
        if (type == '%') d *= 100.0;
        const bool neg = std::signbit(d) && !std::isnan(d);
        char fmtbuf[16];
        char conv = type == '%' ? 'f' : type;
        std::snprintf(fmtbuf, sizeof(fmtbuf), "%%.%d%c", precision < 0 ? 6 : precision, conv);
        // fmtbuf is built above from a fixed pattern + validated conv char; the dynamic format is
        // intentional. Size the output buffer to what snprintf actually needs (a high precision like
        // ".1000f" must NOT be silently truncated to a fixed 64-byte buffer).
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
        int need = std::snprintf(nullptr, 0, fmtbuf, std::fabs(d));
        std::string out(need > 0 ? static_cast<std::size_t>(need) : 0, '\0');
        if (need > 0) std::snprintf(out.data(), static_cast<std::size_t>(need) + 1, fmtbuf, std::fabs(d));
#pragma GCC diagnostic pop
        body = std::move(out);
        if (type == '%') body += "%";
        if (comma) {   // the whole part only: a point, an exponent or a percent sign may follow it; inf and nan have none
            const std::size_t end = std::min(body.find_first_not_of("0123456789"), body.size());
            body = groupThousands(body.substr(0, end)) + body.substr(end);
        }
        signStr = neg ? "-" : (sign == '+' ? "+" : sign == ' ' ? " " : "");
    } else {
        throw KiritoError("unknown format type '" + std::string(1, type) + "'");
    }

    if (width > kMaxRepeat) throw KiritoError("format width too large");
    // Zero padding with ',' grouping pads the whole part with zeros and groups them too
    // (format(1234, "08,d") == "0,001,234"): as many zeros as reach the width, one more if the width falls
    // on a separator. Only the '0' flag's own sign-aware padding does this, not an explicit fill or align.
    if (zero && comma && align == '=' && fill == '0') {
        const std::size_t wholeEnd = std::min(body.find_first_not_of("0123456789,"), body.size());
        std::string whole;
        for (std::size_t k = 0; k < wholeEnd; ++k) if (body[k] != ',') whole += body[k];
        const std::string rest = body.substr(wholeEnd);
        auto groupedLength = [](std::size_t n) { return n + (n - 1) / 3; };
        if (!whole.empty()) {
            while (signStr.size() + groupedLength(whole.size()) + utf8Length(rest) < width) whole.insert(0, 1, '0');
            body = groupThousands(whole) + rest;
        }
    }
    std::string s = signStr + body;
    if (utf8Length(s) >= width) return s;  // width counts CODE POINTS, not bytes (multibyte no longer under-pads)
    std::size_t pad = width - utf8Length(s);
    if (align == '<') return s + std::string(pad, fill);
    if (align == '>') return std::string(pad, fill) + s;
    if (align == '^') return std::string(pad / 2, fill) + s + std::string(pad - pad / 2, fill);
    if (align == '=') return signStr + std::string(pad, fill) + body;  // pad between sign and digits
    return std::string(pad, fill) + s;  // numbers default to right-align
}

// Parse + format in one step (the `format` builtin's path, where the spec is a runtime value).
inline std::string applyFormatSpec(KiritoVM& vm, Handle value, const std::string& spec) {
    return formatWithSpec(vm, value, parseFormatSpec(spec));
}

// --- built-in globals ------------------------------------------------------------------------

// Fully iterate `src` and return its element handles, EACH registered as a GC root in `rs`. Every
// iterable-consuming builtin (map/filter/sorted/all/any/zip/enumerate, the Set/Dict constructors)
// runs a user callback or `_bool_`/`_lt_`/`_hash_` — or rehashes a container — mid-loop; a collection
// triggered by that allocation would sweep the elements not yet consumed (they live only in the
// returned vector), leaving dangling handles. Rooting the whole snapshot up front is the single guard
// against that, so every consumer routes through here instead of re-deriving the pattern. `err` is the
// "not iterable" diagnostic thrown when `src` has no iteration protocol.
inline std::vector<Handle> rootedIterate(KiritoVM& vm, Handle src, RootScope& rs, const char* err) {
    // Prefer lazy iteration when the source streams (range/map/filter/zip/enumerate, a user generator,
    // a file) — drain it once, rooting the iterator and each element. One place bridges lazy→eager for
    // EVERY eager consumer (List()/Set()/Dict()/sorted/reversed/join/update/unpacking/random.sample/…).
    if (auto lazy = vm.arena().deref(src).lazyIterate(vm, src))
        return drainLazy(vm, *lazy, rs);
    auto items = vm.arena().deref(src).iterate(vm);
    if (!items) throw KiritoError(err);
    for (Handle h : items.value()) rs.add(h);
    return std::move(items.value());
}

// Stream each element of `src` to `fn`, rooting it for the call's duration. A LAZY source (range /
// generator / map/filter/zip/enumerate) is pulled one element at a time — O(1) memory, and `fn`
// returning false stops early (so `any`/`all` short-circuit even over an INFINITE generator instead
// of trying to materialize it). An eager source is materialized once (its elements already live in
// memory) and looped. Mirrors drainLazy's rooting (which is GC-soak proven). `err` = the not-iterable
// diagnostic. Use this for reductions (sum/min/max/all/any/prod/join/extend); use rootedIterate when
// the whole sequence is genuinely needed (sorted/List()/reversed/unpacking).
template <class F>
inline void streamIterate(KiritoVM& vm, Handle src, const char* err, F&& fn) {
    Object& o = vm.arena().deref(src);
    if (auto lazy = o.lazyIterate(vm, src)) {
        while (true) {
            auto pull = [&] { LazyRootScope held(vm, *lazy); return lazy->next(vm); };
            auto n = pull();
            if (!n) break;
            LazyRootScope held(vm, *lazy);   // again for `fn`: the pull may have created nested iterators
            RootScope rs(vm);
            rs.add(*n);
            if (!fn(*n)) break;
        }
        return;
    }
    auto items = o.iterate(vm);
    if (!items) throw KiritoError(err);
    RootScope rs(vm);
    for (Handle h : items.value()) rs.add(h);
    for (Handle h : items.value()) if (!fn(h)) break;
}

// =================================================================================================
// Lazy sequence types — range/map/filter/zip/enumerate. Each is an opaque `Iterator`-kind Object that
// streams via lazyIterate() (so `for x in map(f, huge)` never materializes) and drains via iterate()
// for a consumer that needs the whole sequence. Python-lazy: type() reports "map"/"filter"/… and the
// result is NOT a List (no indexing / no ==List) — EXCEPT `range`, which for backward compatibility
// keeps list-style str(), O(1) index/len/contains, and element-wise == against a List.
// =================================================================================================

// Pull ONE element from any iterable, streaming through its LazyIterator when it has one (range /
// generator / file / another combinator), else from a List of its elements, made once. roots() exposes
// everything live so a GC during an allocating pull can't sweep it.
struct SourceCursor {
    std::vector<Handle> held;   // {source, List of its elements}; the latter only for an eager source that was started
    std::unique_ptr<LazyIterator> lazy;
    std::size_t idx = 0;
    bool started = false;
    explicit SourceCursor(Handle source) : held{source, Handle{}} {}
    // The elements go into an arena List, not a buffer of our own: every minor collection would have to look
    // through a whole buffer again.
    void start(KiritoVM& vm) {
        started = true;
        Object& source = vm.arena().deref(held[0]);
        lazy = source.lazyIterate(vm, held[0]);
        if (lazy) return;
        auto items = source.iterate(vm);
        if (!items) throw KiritoError("type '" + source.typeName() + "' is not iterable");
        RootScope rs(vm);
        rs.addAll(*items);
        auto list = std::make_unique<ListVal>();
        list->elems = std::move(*items);
        held[1] = vm.alloc(std::move(list));
    }
    std::optional<Handle> next(KiritoVM& vm) {
        const bool first = !started;
        if (first) start(vm);
        if (!lazy) {
            auto& elems = static_cast<ListVal&>(vm.arena().deref(held[1])).elems;
            if (idx >= elems.size()) return std::nullopt;
            return std::exchange(elems[idx++], Handle{});   // a consumed element is the consumer's to keep alive
        }
        // Bound a pathological cyclic iterator: `_iter_ = Function(self): return iter(self)` (or
        // map(f, self), etc.) re-enters self.lazyIterate on every pull, forming an unbounded NATIVE
        // recursion whose per-level `_iter_` VM call balances the call-depth guard — so only this
        // native-nesting bound catches it (a catchable error, never a stack overflow). Legit combinator
        // nesting (map(filter(map(x)))) is shallow, and sequential pulls of a flat source don't nest, so
        // this fires only on a genuine cycle. Off the hot range path (RangeLazyIterator uses no cursor).
        int& depth = vm.iteratorDepth();
        if (depth >= 200)
            throw KiritoError("iterator recurses too deeply (does _iter_ return iter(self) or form a cycle?)");
        ++depth;
        struct G { int& d; ~G() { --d; } } g{depth};
        if (!first) return lazy->next(vm);
        LazyRootScope fresh(vm, *lazy);   // made just above, so the caller's scope does not know it
        return lazy->next(vm);
    }
    void pushRoots(KiritoVM& vm) {
        vm.pushAuxRoots(&held);
        if (lazy) lazy->pushRoots(vm);
    }
    void roots(std::vector<Handle>& out) {
        out.insert(out.end(), held.begin(), held.end());
        if (lazy) lazy->roots(out);
    }
};

// ---- range ----
struct RangeLazyIterator : LazyIterator {
    int64_t cur, step; int64_t remaining;
    RangeLazyIterator(int64_t start, int64_t st, uint64_t count)
        : cur(start), step(st), remaining(static_cast<int64_t>(count)) {}
    std::optional<Handle> next(KiritoVM& vm) override {
        if (remaining <= 0) return std::nullopt;
        Handle h = vm.makeInt(cur);
        cur = static_cast<int64_t>(static_cast<uint64_t>(cur) + static_cast<uint64_t>(step));  // wrap-safe
        --remaining;
        return h;
    }
    // Produces fresh Integers, holds no persistent Handle → nothing to root.
};
class RangeVal : public Object {
public:
    int64_t start_, stop_, step_;
    RangeVal(int64_t a, int64_t b, int64_t c) : start_(a), stop_(b), step_(c) {}
    uint64_t count() const {
        if (step_ > 0 && stop_ > start_) {
            uint64_t us = static_cast<uint64_t>(step_), span = static_cast<uint64_t>(stop_) - static_cast<uint64_t>(start_);
            return span / us + (span % us != 0 ? 1 : 0);
        }
        if (step_ < 0 && stop_ < start_) {
            uint64_t ns = 0u - static_cast<uint64_t>(step_), span = static_cast<uint64_t>(start_) - static_cast<uint64_t>(stop_);
            return span / ns + (span % ns != 0 ? 1 : 0);
        }
        return 0;
    }
    int64_t at(uint64_t k) const { return static_cast<int64_t>(static_cast<uint64_t>(start_) + static_cast<uint64_t>(step_) * k); }
    ValueKind kind() const override { return ValueKind::Iterator; }
    std::string typeName() const override { return "range"; }
    bool truthy() const override { return count() > 0; }
    void children(std::vector<Handle>&) const override {}
    std::string str(StringifyCtx&) const override {
        uint64_t n = count();
        std::string s = "[";
        for (uint64_t k = 0; k < n; ++k) { if (k) s += ", "; s += std::to_string(at(k)); }
        s += "]";
        return s;
    }
    // A range equals a List with equal elements and a range with the same elements.
    bool equals(const ObjectArena& arena, const Object& other) const override {
        uint64_t n = count();
        if (auto* r = dynamic_cast<const RangeVal*>(&other)) {
            if (r->count() != n) return false;
            if (n == 0) return true;
            if (r->at(0) != at(0)) return false;
            return n == 1 || r->step_ == step_;
        }
        if (other.kind() == ValueKind::List || other.kind() == ValueKind::Array) {
            const auto& l = static_cast<const ListVal&>(other);
            if (l.elems.size() != n) return false;
            for (std::size_t k = 0; k < l.elems.size(); ++k) {
                const Object& e = arena.deref(l.elems[k]);
                const IntVal mine(at(k));
                if (!mine.equals(arena, e) && !e.equals(arena, mine)) return false;   // either side may know the other
            }
            return true;
        }
        return false;
    }
    std::optional<int64_t> length(KiritoVM&) override { return static_cast<int64_t>(count()); }
    bool contains(int64_t x) const {
        // Offset/modulo in UNSIGNED (matching count()/at()): a range can span more than half the int64
        // domain within the element cap (a large step), so `x - start_` would signed-overflow (UB) even
        // for an in-range x — e.g. `0 in range(INT64_MIN, INT64_MAX, 6e12)`.
        if (step_ > 0) {
            if (x < start_ || x >= stop_) return false;
            return (static_cast<uint64_t>(x) - static_cast<uint64_t>(start_)) % static_cast<uint64_t>(step_) == 0;
        }
        if (x > start_ || x <= stop_) return false;
        uint64_t negstep = 0u - static_cast<uint64_t>(step_);   // |step|, valid even for INT64_MIN
        return (static_cast<uint64_t>(start_) - static_cast<uint64_t>(x)) % negstep == 0;
    }
    // As in a List, any value equal to an element counts; only Integers and Floats are found without a search.
    bool contains(KiritoVM& vm, Handle v) override {
        const Object& o = vm.arena().deref(v);
        if (o.kind() == ValueKind::Integer) return contains(static_cast<const IntVal&>(o).value());
        if (o.kind() == ValueKind::Float) {
            const double d = static_cast<const FloatVal&>(o).value();
            return doubleFitsInt64(d) && d == std::floor(d) && contains(static_cast<int64_t>(d));
        }
        if (o.kind() != ValueKind::Instance) return false;
        for (uint64_t k = 0, n = count(); k < n; ++k) {
            RootScope rs(vm);
            if (kiEquals(vm, rs.add(vm.makeInt(at(k))), v)) return true;
        }
        return false;
    }
    Handle getItem(KiritoVM& vm, std::span<const Handle> keys) override {
        Handle k = singleKey(*this, keys);
        if (const auto sliced = sliceByValue(vm, *this, k)) return *sliced;
        const Object& ko = vm.arena().deref(k);
        if (ko.kind() != ValueKind::Integer) throw KiritoError("range indices must be Integers or a Slice");
        int64_t i = static_cast<const IntVal&>(ko).value();
        int64_t n = static_cast<int64_t>(count());
        if (i < 0) i += n;
        if (i < 0 || i >= n) throw KiritoError("range index out of range");
        return vm.makeInt(at(static_cast<uint64_t>(i)));
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        uint64_t n = count();
        if (n > kMaxRangeCount) throw KiritoError("range too large");  // materialization guard (defensive)
        RootScope rs(vm);
        std::vector<Handle> out;
        out.reserve(static_cast<std::size_t>(n));
        for (uint64_t k = 0; k < n; ++k) out.push_back(rs.add(vm.makeInt(at(k))));
        return out;
    }
    Handle slice(KiritoVM& vm, Handle a, Handle b, Handle c) override {
        auto items = iterate(vm);              // bounded by the range cap
        RootScope rs(vm);
        for (Handle h : *items) rs.add(h);      // re-root across alloc (iterate's own scope has ended)
        auto lv = std::make_unique<ListVal>();
        lv->elems = std::move(*items);
        Handle lh = rs.add(vm.alloc(std::move(lv)));
        return vm.arena().deref(lh).slice(vm, a, b, c);
    }
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        return std::make_unique<RangeLazyIterator>(start_, step_, count());
    }
};

// Whether a range and a List, given in either order, are equal; nullopt for any other pair. RangeVal::equals has
// no VM to call an element's `_eq_` with.
inline std::optional<bool> rangeEqualsList(KiritoVM& vm, Handle a, Handle b) {
    const bool rangeFirst = dynamic_cast<const RangeVal*>(&vm.arena().deref(a)) != nullptr;
    const auto* range = dynamic_cast<const RangeVal*>(&vm.arena().deref(rangeFirst ? a : b));
    const Object& other = vm.arena().deref(rangeFirst ? b : a);
    if (!range || other.kind() != ValueKind::List) return std::nullopt;
    const auto& elems = static_cast<const ListVal&>(other).elems;
    const uint64_t n = range->count();
    RootScope rs(vm);   // a user `_eq_` may resize the List or drop the last reference to either side
    rs.add(a);
    rs.add(b);
    if (elems.size() != n) return false;
    for (uint64_t k = 0; k < n && k < elems.size(); ++k) {
        RootScope element(vm);
        const Handle mine = element.add(vm.makeInt(range->at(k)));
        const Handle theirs = elems[static_cast<std::size_t>(k)];
        if (!(rangeFirst ? kiEquals(vm, mine, theirs) : kiEquals(vm, theirs, mine))) return false;
    }
    return elems.size() == n;
}

// ---- map ----
struct MapLazyIterator : LazyIterator {
    Handle fn; std::vector<Handle> fnRoot; SourceCursor src;
    MapLazyIterator(Handle f, Handle s) : fn(f), fnRoot{f}, src(s) {}
    std::optional<Handle> next(KiritoVM& vm) override {
        auto x = src.next(vm);                  // may make the List of the elements (fresh String chars etc.)
        if (!x) return std::nullopt;
        LazyRootScope held(vm, *this);          // the un-consumed source must outlive the allocating call
        RootScope rs(vm); rs.add(*x);
        std::array<Handle, 1> args{*x};
        return vm.arena().deref(fn).call(vm, args);
    }
    void roots(std::vector<Handle>& out) override { out.push_back(fn); src.roots(out); }
    void pushRoots(KiritoVM& vm) override { vm.pushAuxRoots(&fnRoot); src.pushRoots(vm); }
};
class MapVal : public Object {
public:
    Handle fn_, src_;
    MapVal(Handle f, Handle s) : fn_(f), src_(s) {}
    ValueKind kind() const override { return ValueKind::Iterator; }
    std::string typeName() const override { return "map"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<map object>"; }
    bool equals(const ObjectArena&, const Object& o) const override { return this == &o; }
    void children(std::vector<Handle>& out) const override { out.push_back(fn_); out.push_back(src_); }
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        return std::make_unique<MapLazyIterator>(fn_, src_);
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        RootScope rs(vm); auto it = lazyIterate(vm, Handle{}); return drainLazy(vm, *it, rs);
    }
};

// ---- filter ----
struct FilterLazyIterator : LazyIterator {
    Handle fn; std::vector<Handle> fnRoot; SourceCursor src;
    FilterLazyIterator(Handle f, Handle s) : fn(f), fnRoot{f}, src(s) {}
    std::optional<Handle> next(KiritoVM& vm) override {
        while (true) {
            auto x = src.next(vm);
            if (!x) return std::nullopt;
            LazyRootScope held(vm, *this);
            RootScope rs(vm); rs.add(*x);
            std::array<Handle, 1> args{*x};
            if (vm.arena().deref(vm.arena().deref(fn).call(vm, args)).truthy()) return *x;
        }
    }
    void roots(std::vector<Handle>& out) override { out.push_back(fn); src.roots(out); }
    void pushRoots(KiritoVM& vm) override { vm.pushAuxRoots(&fnRoot); src.pushRoots(vm); }
};
class FilterVal : public Object {
public:
    Handle fn_, src_;
    FilterVal(Handle f, Handle s) : fn_(f), src_(s) {}
    ValueKind kind() const override { return ValueKind::Iterator; }
    std::string typeName() const override { return "filter"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<filter object>"; }
    bool equals(const ObjectArena&, const Object& o) const override { return this == &o; }
    void children(std::vector<Handle>& out) const override { out.push_back(fn_); out.push_back(src_); }
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        return std::make_unique<FilterLazyIterator>(fn_, src_);
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        RootScope rs(vm); auto it = lazyIterate(vm, Handle{}); return drainLazy(vm, *it, rs);
    }
};

// ---- zip ----
struct ZipLazyIterator : LazyIterator {
    std::vector<SourceCursor> cursors;
    std::optional<Handle> next(KiritoVM& vm) override {
        if (cursors.empty()) return std::nullopt;
        RootScope rs(vm);
        auto tup = std::make_unique<ListVal>();
        // Registered by address, so a List that a pull below makes is covered from that moment.
        LazyRootScope held(vm, *this);
        for (auto& c : cursors) {
            auto e = c.next(vm);            // may make the List of the elements (fresh String chars etc.)
            if (!e) return std::nullopt;    // shortest source exhausted -> zip ends
            tup->elems.push_back(rs.add(*e));
            if (c.lazy) c.lazy->pushRoots(vm);   // nested iterators this pull may have created
        }
        return vm.alloc(std::move(tup));
    }
    PullResult nextUnpacked(KiritoVM& vm, std::span<Handle> out) override {   // same pull order as next()
        if (out.size() != cursors.size()) return PullResult::Unsupported;
        for (std::size_t i = 0; i < out.size(); ++i) {
            auto e = cursors[i].next(vm);
            if (!e) return PullResult::Exhausted;
            out[i] = *e;
        }
        return PullResult::Filled;
    }
    void roots(std::vector<Handle>& out) override { for (auto& c : cursors) c.roots(out); }
    void pushRoots(KiritoVM& vm) override { for (auto& c : cursors) c.pushRoots(vm); }
};
class ZipVal : public Object {
public:
    std::vector<Handle> srcs_;
    explicit ZipVal(std::vector<Handle> s) : srcs_(std::move(s)) {}
    ValueKind kind() const override { return ValueKind::Iterator; }
    std::string typeName() const override { return "zip"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<zip object>"; }
    bool equals(const ObjectArena&, const Object& o) const override { return this == &o; }
    void children(std::vector<Handle>& out) const override { for (Handle h : srcs_) out.push_back(h); }
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        auto it = std::make_unique<ZipLazyIterator>();
        for (Handle s : srcs_) it->cursors.emplace_back(s);
        return it;
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        RootScope rs(vm); auto it = lazyIterate(vm, Handle{}); return drainLazy(vm, *it, rs);
    }
};

// ---- enumerate ----
struct EnumerateLazyIterator : LazyIterator {
    SourceCursor src; int64_t i; bool pastLast = false;   // pastLast: the index after 2**63-1 was asked for
    EnumerateLazyIterator(Handle s, int64_t start) : src(s), i(start) {}
    // The index of the element just pulled. Throws only when an index beyond the Integer range must be produced.
    int64_t takeIndex() {
        if (pastLast) throwIntegerOverflow(std::to_string(INT64_MAX) + " + 1");
        const int64_t idx = i;
        if (i == INT64_MAX) pastLast = true; else ++i;
        return idx;
    }
    std::optional<Handle> next(KiritoVM& vm) override {
        auto x = src.next(vm);
        if (!x) return std::nullopt;
        LazyRootScope held(vm, *this);
        RootScope rs(vm); rs.add(*x);
        Handle idx = rs.add(vm.makeInt(takeIndex()));
        auto pair = std::make_unique<ListVal>();
        pair->elems.push_back(idx);
        pair->elems.push_back(*x);
        return vm.alloc(std::move(pair));
    }
    PullResult nextUnpacked(KiritoVM& vm, std::span<Handle> out) override {
        if (out.size() != 2) return PullResult::Unsupported;
        auto x = src.next(vm);
        if (!x) return PullResult::Exhausted;
        out[1] = *x;                 // first: making the index may collect
        out[0] = vm.makeInt(takeIndex());
        return PullResult::Filled;
    }
    void roots(std::vector<Handle>& out) override { src.roots(out); }
    void pushRoots(KiritoVM& vm) override { src.pushRoots(vm); }
};
class EnumerateVal : public Object {
public:
    Handle src_; int64_t start_;
    EnumerateVal(Handle s, int64_t start) : src_(s), start_(start) {}
    ValueKind kind() const override { return ValueKind::Iterator; }
    std::string typeName() const override { return "enumerate"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<enumerate object>"; }
    bool equals(const ObjectArena&, const Object& o) const override { return this == &o; }
    void children(std::vector<Handle>& out) const override { out.push_back(src_); }
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        return std::make_unique<EnumerateLazyIterator>(src_, start_);
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        RootScope rs(vm); auto it = lazyIterate(vm, Handle{}); return drainLazy(vm, *it, rs);
    }
};

// ---- iter(iterable): the explicit iterator over any iterable. A class becomes iterable by having
// `_iter_(self)` return one (or any native iterator, or a `_next_`-style user iterator) — a bare List
// from `_iter_` is not accepted. Delegates to the source's own iteration (streams a lazy source,
// drains an eager one) via a SourceCursor, so it is memory-light and re-iterable like map/filter. ----
struct IterLazyIterator : LazyIterator {
    SourceCursor src;
    explicit IterLazyIterator(Handle s) : src(s) {}
    std::optional<Handle> next(KiritoVM& vm) override { return src.next(vm); }
    void roots(std::vector<Handle>& out) override { src.roots(out); }
    void pushRoots(KiritoVM& vm) override { src.pushRoots(vm); }
};
class IterVal : public Object {
public:
    Handle src_;
    explicit IterVal(Handle s) : src_(s) {}
    ValueKind kind() const override { return ValueKind::Iterator; }
    std::string typeName() const override { return "iterator"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<iterator>"; }
    bool equals(const ObjectArena&, const Object& o) const override { return this == &o; }
    void children(std::vector<Handle>& out) const override { out.push_back(src_); }
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override {
        return std::make_unique<IterLazyIterator>(src_);
    }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        RootScope rs(vm); auto it = lazyIterate(vm, Handle{}); return drainLazy(vm, *it, rs);
    }
};

// Spread an iterable `value` across `n` unpack slots, with an optional starred slot at `starIndex`
// (-1 if none) that absorbs the surplus into a List. Returns the n slot values (the caller must root
// them). Used by the bytecode engine's Unpack opcode (var/for/tuple-assign destructuring).
inline std::vector<Handle> spreadValues(KiritoVM& vm, Handle value, std::size_t n, int starIndex,
                                        SourceSpan span) {
    RootScope rs(vm);  // keep iterated (possibly freshly-allocated) items alive during the alloc below
    const bool exact = starIndex == -1;
    Object& source = vm.arena().deref(value);
    std::vector<Handle> v;
    std::string surplus;
    if (const auto lazy = source.lazyIterate(vm, value)) {
        // One element past the targets proves a surplus; pulling the rest might never end.
        v = exact ? drainLazy(vm, *lazy, rs, n + 1) : drainLazy(vm, *lazy, rs);
        const auto* range = dynamic_cast<const RangeVal*>(&source);
        surplus = range ? std::to_string(range->count()) : "at least " + std::to_string(v.size());
    } else {
        auto items = source.iterate(vm);
        if (!items) throw KiritoError("cannot unpack non-iterable '" + source.typeName() + "'", span);
        v = std::move(*items);
        rs.addAll(v);
        surplus = std::to_string(v.size());
    }
    std::vector<Handle> slots(n);
    if (exact) {
        if (v.size() != n)
            throw KiritoError("expected " + std::to_string(n) + " values to unpack, got " +
                              (v.size() > n ? surplus : std::to_string(v.size())), span);
        for (std::size_t i = 0; i < n; ++i) slots[i] = v[i];
    } else {
        std::size_t before = static_cast<std::size_t>(starIndex), after = n - 1 - before;
        if (v.size() < before + after)
            throw KiritoError("expected at least " + std::to_string(before + after) +
                              " values to unpack, got " + std::to_string(v.size()), span);
        for (std::size_t i = 0; i < before; ++i) slots[i] = v[i];
        auto mid = std::make_unique<ListVal>();
        for (std::size_t i = before; i < v.size() - after; ++i) mid->elems.push_back(v[i]);
        slots[before] = vm.alloc(std::move(mid));
        for (std::size_t j = 0; j < after; ++j) slots[n - 1 - j] = v[v.size() - 1 - j];
    }
    return slots;
}

inline void KiritoVM::installBuiltins() {
    auto& g = static_cast<EnvValue&>(arena_.deref(global_));
    auto def = [&](const char* name, NativeFn fn) {
        g.define(arena(), name, alloc(std::make_unique<NativeFunction>(name, std::move(fn))));
    };
    // Like def, but with a declared signature so the builtin accepts keyword arguments and defaults
    // and describes itself under `inspect`.
    auto defSig = [&](const char* name, std::vector<NativeParam> sig, std::string ret, NativeFn fn) {
        g.define(arena(), name, alloc(std::make_unique<NativeFunction>(name, std::move(sig), std::move(ret), std::move(fn))));
    };

    // StopIteration — the built-in sentinel a generator's _next_ raises to end iteration. It is a plain
    // class value in the global scope, so `throw StopIteration()` inside _next_ stops a `for`/`sum`/…,
    // and `catch StopIteration as e` / `isinstance(e, StopIteration)` match it via the class chain.
    {
        auto sc = std::make_unique<ClassValue>();
        sc->name = "StopIteration";
        Handle sch = alloc(std::move(sc));
        static_cast<ClassValue&>(arena_.deref(sch)).selfHandle = sch;
        g.define(arena(), "StopIteration", sch);
        stopIterationClass_ = sch;  // cache for identity-based sentinel matching (see isStopIteration)
    }

    defSig("len", {{"x"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        if (args.size() != 1) throw KiritoError("len expected 1 argument");
        return vm.makeInt(vm.arena().deref(args[0]).length(vm).value());
    });

    // slice(start, stop, step = None) -> a Slice value (the same value the `a:b:c` subscript literal
    // builds). Use None for an omitted bound: slice(None, 4) is `:4`, slice(2, None) is `2:`.
    defSig("slice", {{"start"}, {"stop"}, {"step", "", none()}}, "Slice",
           [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args args(vm, a, "slice");
        return vm.alloc(std::make_unique<SliceVal>(args[0].handle(), args[1].handle(), args[2].handle()));
    });

    defSig("import", {{"name", "String"}}, "Module", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        if (args.size() != 1) throw KiritoError("import expected 1 argument");
        const Object& a = vm.arena().deref(args[0]);
        if (a.kind() != ValueKind::String) throw KiritoError("import expects a String module name");
        return vm.importModule(static_cast<const StrVal&>(a).value());
    });

    // Type constructors double as converters: Integer("42"), String(n), ...
    // Signatured so they accept a keyword arg (Integer(x = "42")) and describe themselves to inspect.
    defSig("Integer", {{"x"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        if (args.size() != 1) throw KiritoError("Integer expected 1 argument");
        const Object& o = vm.arena().deref(args[0]);
        switch (o.kind()) {
            case ValueKind::Integer: { return args[0]; } break;
            case ValueKind::Bool: { return vm.makeInt(static_cast<const BoolVal&>(o).value() ? 1 : 0); } break;
            case ValueKind::Float: {
                double d = static_cast<const FloatVal&>(o).value();
                // Casting a non-finite or out-of-range double to int64 is UB; the shared checked
                // convert (builtins.hpp) rejects it cleanly — one guard for every float→int site.
                return vm.makeInt(toInt64Checked(d, "Integer"));
            } break;
            case ValueKind::String: {
                const std::string& s = static_cast<const StrVal&>(o).value();
                try {
                    // Find the value's start (skip leading whitespace + optional sign)
                    std::size_t i = 0;
                    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
                    bool neg = false;
                    if (i < s.size() && (s[i] == '+' || s[i] == '-')) { neg = (s[i] == '-'); ++i; }
                    // Detect base from a 0x/0X/0o/0O/0b/0B prefix; default base 10.
                    int base = 10;
                    if (i + 1 < s.size() && s[i] == '0') {
                        char c = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i + 1])));
                        if (c == 'x') { base = 16; i += 2; }
                        else if (c == 'o') { base = 8; i += 2; }
                        else if (c == 'b') { base = 2; i += 2; }
                    }
                    if (i == s.size() || (base != 10 && i == 0))
                        throw std::invalid_argument("empty value");
                    // std::stoll independently re-skips whitespace and re-parses a sign, which would
                    // let "--5", "+ 5", "0x-5", "0b -1" slip through after we already consumed our own
                    // sign/prefix. Require an actual base digit right here so such malformed input is
                    // rejected by the Integer() constructor.
                    auto isBaseDigit = [base](char ch) -> bool {
                        if (ch >= '0' && ch <= '9') return (ch - '0') < (base < 10 ? base : 10);
                        char lc = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                        return base > 10 && lc >= 'a' && lc < 'a' + (base - 10);
                    };
                    if (!isBaseDigit(s[i])) throw std::invalid_argument("no digit after sign/prefix");
                    // std::stoull itself accepts a "0x" prefix in base 16, and some C libraries "0b" in base
                    // 2, so a DOUBLED prefix like "0x0x5" would slip through and parse as 5. A letter that is
                    // no digit of the base is never valid after the first digit.
                    if (i + 1 < s.size() && std::isalpha(static_cast<unsigned char>(s[i + 1])) && !isBaseDigit(s[i + 1]))
                        throw std::invalid_argument("embedded base prefix");
                    std::size_t pos = 0;
                    // The magnitude in any base must fit an Integer, as for decimal: "0xFFFFFFFFFFFFFFFF" is
                    // 2**64-1, not -1 (a bit pattern of that width is bits.u64.fromhex). `stoull` alone only
                    // rejects >= 2**64, so the [2**63, 2**64) window is range-checked below.
                    uint64_t mag = std::stoull(s.substr(i), &pos, base);
                    // Reject trailing garbage (e.g. "42abc", "12.5") — surrounding whitespace allowed.
                    std::size_t end = i + pos;
                    while (end < s.size() && std::isspace(static_cast<unsigned char>(s[end]))) ++end;
                    if (end != s.size()) throw std::invalid_argument("trailing");
                    // A non-negative value must fit INT64_MAX; a negative one may reach |INT64_MIN| = 2**63.
                    if (mag > (neg ? static_cast<uint64_t>(INT64_MAX) + 1ULL : static_cast<uint64_t>(INT64_MAX)))
                        throw std::out_of_range("magnitude exceeds the 64-bit Integer range");
                    return vm.makeInt(static_cast<int64_t>(neg ? (~mag + 1ULL) : mag));
                } catch (...) {
                    throw KiritoError("cannot convert String to Integer: '" + s + "'");
                }
            } break;
            default: { throw KiritoError("cannot convert '" + o.typeName() + "' to Integer"); } break;
        }
    });

    defSig("Float", {{"x"}}, "Float", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        if (args.size() != 1) throw KiritoError("Float expected 1 argument");
        const Object& o = vm.arena().deref(args[0]);
        switch (o.kind()) {
            case ValueKind::Float: { return args[0]; } break;
            case ValueKind::Integer: {
                return vm.makeFloat(static_cast<double>(static_cast<const IntVal&>(o).value()));
            } break;
            case ValueKind::Bool: { return vm.makeFloat(static_cast<const BoolVal&>(o).value() ? 1.0 : 0.0); } break;
            case ValueKind::String: {
                const std::string& s = static_cast<const StrVal&>(o).value();
                try {
                    // strtod accepts C99 hex-float syntax ("0x1p4"); the Float() constructor rejects it.
                    // Refuse the 0x/0X prefix (decimal "inf"/"nan" still parse).
                    std::size_t j = 0;
                    while (j < s.size() && std::isspace(static_cast<unsigned char>(s[j]))) ++j;
                    if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
                    if (j + 1 < s.size() && s[j] == '0' && (s[j + 1] == 'x' || s[j + 1] == 'X'))
                        throw std::invalid_argument("hex float literal");
                    std::size_t pos = 0;
                    double v = parseDouble(s, &pos);
                    while (pos < s.size() && std::isspace(static_cast<unsigned char>(s[pos]))) ++pos;
                    if (pos != s.size()) throw std::invalid_argument("trailing");
                    return vm.makeFloat(v);
                } catch (...) {
                    throw KiritoError("cannot convert String to Float: '" + s + "'");
                }
            } break;
            default: { throw KiritoError("cannot convert '" + o.typeName() + "' to Float"); } break;
        }
    });

    defSig("String", {{"x"}}, "String", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        if (args.size() != 1) throw KiritoError("String expected 1 argument");
        return vm.makeString(vm.stringify(args[0]));
    });

    defSig("Bool", {{"x"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        if (args.size() != 1) throw KiritoError("Bool expected 1 argument");
        return vm.makeBool(vm.arena().deref(args[0]).truthy());
    });

    // Bytes(x[, encoding]) — a raw byte sequence from a List of Integers (0..255), an Integer n
    // (n zero bytes), a String (encoded; default utf-8), or another Bytes (copied).
    defSig("Bytes", {{"x", "", none()}, {"encoding", "", none()}}, "Bytes", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        bool encodingGiven = args.size() > 1 && vm.arena().deref(args[1]).kind() != ValueKind::None;
        if (encodingGiven && (args.empty() || vm.arena().deref(args[0]).kind() != ValueKind::String))
            throw KiritoError("Bytes(): an encoding applies only to a String, got " +
                              std::string(args.empty() ? "no value" : vm.arena().deref(args[0]).typeName()));
        if (args.empty() || vm.arena().deref(args[0]).kind() == ValueKind::None)
            return vm.alloc(std::make_unique<BytesVal>(std::string()));  // initialized empty value, not the deserializer shell
        std::string enc = encodingGiven ? Value(vm, args[1]).asStringRef("Bytes encoding") : std::string("utf-8");
        return makeBytes(vm, args[0], enc);
    });
    // Bytes.fromhex equivalent as a free builtin: fromhex("48 65") -> Bytes.
    defSig("fromhex", {{"s", "String"}}, "Bytes", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        return vm.alloc(std::make_unique<BytesVal>(bytesutil::fromHex(Value(vm, args[0]).asStringRef("fromhex"))));
    });
    // Reconstruct a Bytes from its serialized (latin-1 String) state.
    registerDeserializer("Bytes", [](KiritoVM& vm, Handle) -> Handle {
        return vm.alloc(std::make_unique<BytesVal>());
    });

    // Collection constructors: List()/Set()/Dict() build an empty collection; List(iterable) and
    // Set(iterable) build from any iterable. (Literals [] {} {,} remain the idiomatic shorthand.)
    // The `iterable` parameter is keyword-callable (List(iterable = xs)); its None default means
    // "no source" -> an empty collection.
    defSig("List", {{"iterable", "", none()}}, "List", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        RootScope rs(vm);
        auto list = std::make_unique<ListVal>();
        if (!args.empty() && vm.arena().deref(args[0]).kind() != ValueKind::None)
            list->elems = rootedIterate(vm, args[0], rs, "List() argument must be iterable");
        return vm.alloc(std::move(list));
    });
    defSig("Set", {{"iterable", "", none()}}, "Set", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        RootScope rs(vm);
        Handle sh = rs.add(vm.alloc(std::make_unique<SetVal>()));
        auto& s = static_cast<SetVal&>(vm.arena().deref(sh));
        if (!args.empty() && vm.arena().deref(args[0]).kind() != ValueKind::None) {
            auto items = rootedIterate(vm, args[0], rs, "Set() argument must be iterable");
            for (Handle h : items) s.add(vm.arena(), h);
        }
        return sh;
    });
    defSig("Dict", {{"iterable", "", none()}}, "Dict", [](KiritoVM& vm, std::span<const Handle> args) -> Handle {
        if (!args.empty() && vm.arena().deref(args[0]).kind() == ValueKind::Dict)
            return copyDict(vm, static_cast<const DictVal&>(vm.arena().deref(args[0])));
        RootScope rs(vm);
        Handle dh = rs.add(vm.alloc(std::make_unique<DictVal>()));
        auto& d = static_cast<DictVal&>(vm.arena().deref(dh));
        if (!args.empty() && vm.arena().deref(args[0]).kind() != ValueKind::None) {
            // Dict(pairs): each item is an iterable [key, value].
            auto items = rootedIterate(vm, args[0], rs, "Dict() argument must be iterable of pairs");
            for (Handle h : items) {
                auto pair = rootedIterate(vm, h, rs, "Dict() items must be [key, value] pairs");
                if (pair.size() != 2) throw KiritoError("Dict() items must be [key, value] pairs");
                d.set(vm.arena(), pair[0], pair[1]);   // key/value rooted by rootedIterate before set()
            }
        }
        return dh;
    });

    defSig("abs", {{"x", "Number"}}, "Number", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        const Object& o = vm.arena().deref(a[0]);
        if (o.kind() == ValueKind::Integer) {
            return vm.makeInt(checkedAbs(static_cast<const IntVal&>(o).value()));
        }
        if (o.kind() == ValueKind::Float) return vm.makeFloat(std::fabs(static_cast<const FloatVal&>(o).value()));
        throw KiritoError("abs expects a number");
    });
    defSig("round", {{"x", "Number"}, {"ndigits", "", none()}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.empty()) throw KiritoError("round expected at least 1 argument");
        const Object& xo = vm.arena().deref(a[0]);
        if (!isNumeric(xo)) throw KiritoError("round expects a number");
        double x = asDouble(xo);
        // ndigits given (and not the None default) -> round to that many decimals, yielding a Float;
        // otherwise round to the nearest Integer.
        if (a.size() >= 2 && vm.arena().deref(a[1]).kind() != ValueKind::None) {
            const Object& no = vm.arena().deref(a[1]);
            if (no.kind() != ValueKind::Integer) throw KiritoError("round ndigits must be an Integer");
            int64_t nd = static_cast<const IntVal&>(no).value();
            // Extreme ndigits: beyond a double's reach, pow(10, nd) would overflow to inf and yield
            // NaN. Rounding to more places than a double holds is a no-op; rounding past its magnitude
            // gives a signed zero (e.g. round(x, 10**18) / round(x, -10**18)).
            if (nd > 323) return vm.makeFloat(x);
            if (nd < -323) return vm.makeFloat(std::copysign(0.0, x));
            // Scale with long double so the intermediate x*f doesn't double-round (e.g. 2.675*100 in
            // plain double becomes 267.5 -> 268; in extended precision it stays 267.4999... -> 267,
            // i.e. round(2.675, 2) == 2.67). Keeps Kirito's documented half-away-from-zero rounding.
#if LDBL_MANT_DIG > DBL_MANT_DIG
            long double f = std::pow(10.0L, static_cast<long double>(nd));
            return vm.makeFloat(static_cast<double>(std::round(static_cast<long double>(x) * f) / f));
#else
            // No extended precision here (e.g. MSVC, where long double == double): the extended-precision
            // scaling trick above is a no-op, so `x * 10^nd` double-rounds and round(2.675, 2) would be
            // wrong. Fall back to the C library's correctly-rounded decimal conversion (platform-
            // independent) for nd >= 0; for negative nd, scaling in double is exact enough (10^|nd| is a
            // power of ten within double's integer range for the reachable |nd| <= 323).
            if (nd >= 0) {
                char buf[512];
                std::snprintf(buf, sizeof(buf), "%.*f", static_cast<int>(nd), x);
                return vm.makeFloat(std::strtod(buf, nullptr));
            }
            double f = std::pow(10.0, static_cast<double>(nd));
            double scaled = x * f;
            double r = (scaled >= 0.0) ? std::floor(scaled + 0.5) : std::ceil(scaled - 0.5);
            return vm.makeFloat(r / f);
#endif
        }
        if (xo.kind() == ValueKind::Integer) return a[0];   // a Float could not hold every Integer
        if (std::isnan(x)) throw KiritoError("cannot round NaN to Integer");
        if (std::isinf(x)) throw KiritoError("cannot round infinity to Integer");
        if (!doubleFitsInt64(x)) throw KiritoError("rounded value out of Integer range");
        return vm.makeInt(static_cast<int64_t>(std::llround(x)));  // round(x) -> Integer
    });
    // range is variadic by position (range(stop) / range(start, stop) / range(start, stop, step))
    // but also names its three parameters: start, stop (alias end), and step. Positionals bind by the
    // classic count rule; keywords then fill or override any slot a positional didn't claim — a clash
    // (e.g. range(2, 5, start=1)) is an error, as is a missing stop.
    g.define(arena(), "range", alloc(std::make_unique<NativeFunction>("range",
        NativeFnKw([](KiritoVM& vm, std::span<const Handle> a, std::span<const NamedArg> named) -> Handle {
        auto iv = [&](Handle h) {
            const Object& o = vm.arena().deref(h);
            if (o.kind() != ValueKind::Integer) throw KiritoError("range expects Integers");
            return static_cast<const IntVal&>(o).value();
        };
        int64_t start = 0, stop = 0, step = 1;
        bool hasStart = false, hasStop = false, hasStep = false;
        // Keywords first, so the lone-positional-is-stop overload knows whether stop was named.
        for (const auto& na : named) {
            if (na.name == "start") {
                if (hasStart) throw KiritoError("range() got multiple values for 'start'");
                start = iv(na.value); hasStart = true;
            } else if (na.name == "stop" || na.name == "end") {
                if (hasStop) throw KiritoError("range() got multiple values for 'stop'");
                stop = iv(na.value); hasStop = true;
            } else if (na.name == "step") {
                if (hasStep) throw KiritoError("range() got multiple values for 'step'");
                step = iv(na.value); hasStep = true;
            } else throw KiritoError("range() got an unexpected keyword argument '" + na.name + "'");
        }
        if (a.size() > 3) throw KiritoError("range expects 1 to 3 positional arguments");
        if (a.size() == 1 && !hasStop) {
            stop = iv(a[0]); hasStop = true;          // range(stop) overload (when stop isn't a keyword)
        } else {                                       // otherwise positionals map 0->start, 1->stop, 2->step
            if (a.size() >= 1) { if (hasStart) throw KiritoError("range() got multiple values for 'start'");
                                 start = iv(a[0]); hasStart = true; }
            if (a.size() >= 2) { if (hasStop) throw KiritoError("range() got multiple values for 'stop'");
                                 stop = iv(a[1]); hasStop = true; }
            if (a.size() >= 3) { if (hasStep) throw KiritoError("range() got multiple values for 'step'");
                                 step = iv(a[2]); hasStep = true; }
        }
        if (!hasStop) throw KiritoError("range() missing required argument 'stop'");
        if (step == 0) throw KiritoError("range step cannot be zero");
        // range materializes a List (no lazy generators yet), so reject a count that would exhaust
        // memory up front rather than OOM mid-build.
        // Compute the span and count entirely in unsigned 64-bit: a signed `stop - start` overflows
        // when the endpoints straddle the int64 range (e.g. stop>0, start=INT64_MIN), and `-step`
        // overflows for step==INT64_MIN. The unsigned differences are exact since the true span fits
        // in uint64.
        // ceil(span / |step|) without the `span + |step| - 1` overflow (span can be up to 2^64-1 when
        // the endpoints straddle the int64 range, e.g. start=INT64_MIN, stop=INT64_MAX).
        uint64_t count = 0;
        if (step > 0 && stop > start) {
            uint64_t us = static_cast<uint64_t>(step);
            uint64_t span = static_cast<uint64_t>(stop) - static_cast<uint64_t>(start);
            count = span / us + (span % us != 0 ? 1 : 0);
        } else if (step < 0 && stop < start) {
            uint64_t negstep = 0u - static_cast<uint64_t>(step);  // |step|, valid even for INT64_MIN
            uint64_t span = static_cast<uint64_t>(start) - static_cast<uint64_t>(stop);
            count = span / negstep + (span % negstep != 0 ? 1 : 0);
        }
        if (count > kMaxRangeCount) throw KiritoError("range too large");  // element-count cap kept even
        // though range is now LAZY: it preserves the "range too large" contract AND bounds the cost of
        // any materializing op (str/eager iterate/slice). Iteration itself is O(1) memory (RangeVal).
        return vm.alloc(std::make_unique<RangeVal>(start, stop, step));
    }))));
    defSig("sum", {{"iterable"}, {"start", "", makeInt(0)}}, "Number", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // Fast path: pure Integer/Float via an int64/double accumulator (streams -> O(1) memory). If a
        // non-scalar element appears (BigInt/Complex/anything with its own `+`), switch to a generic
        // Handle accumulator folded with applyBinaryOp(Add) so the aggregate isn't limited to the two
        // native scalar kinds (F07-9). The accumulator is updated from inside streamIterate's per-element
        // RootScope, hence AuxRoots.
        AuxRoots<2> gRoots(vm);   // [0] = accumulator, [1] = the scalar transient during the seed
        bool isFloat = false, generic = false;
        double f = 0;
        // The exact Integer total as wraps * 2**64 + low: only the final total must fit an Integer, so an intermediate
        // that leaves the range ([MAX, 1, -1]) is no error, and a Float element later makes the result the Float total.
        uint64_t low = 0;
        int64_t wraps = 0;
        auto addInteger = [&](int64_t v) {
            const uint64_t before = low;
            low += static_cast<uint64_t>(v);
            wraps += (low < before ? 1 : 0) - (v < 0 ? 1 : 0);   // a negative v added as unsigned is v + 2**64
        };
        auto scalarHandle = [&]() -> Handle {
            if (isFloat) return vm.makeFloat(f);
            const bool fits = (wraps == 0 && low <= static_cast<uint64_t>(INT64_MAX)) ||
                              (wraps == -1 && low > static_cast<uint64_t>(INT64_MAX));
            if (!fits) throwIntegerOverflow("sum of the Integers");
            return vm.makeInt(static_cast<int64_t>(low));
        };
        if (a.size() > 1) {  // optional start value (default 0)
            const Object& st = vm.arena().deref(a[1]);
            if (st.kind() == ValueKind::Float) { isFloat = true; f = static_cast<const FloatVal&>(st).value(); }
            else if (st.kind() == ValueKind::Integer) { int64_t v = static_cast<const IntVal&>(st).value(); addInteger(v); f = static_cast<double>(v); }
            // A non-scalar start only seeds the generic fold if it is a numeric-like value type
            // (BigInt/Complex/user `_add_`, all ValueKind::Instance). A String/List/Bytes start is
            // rejected — sum concatenates nothing (the deliberate "no list start concat" contract).
            else if (st.kind() == ValueKind::Instance) { generic = true; gRoots[0] = a[1]; }
            else throw KiritoError("sum start must be a number");
        }
        streamIterate(vm, a[0], "sum() argument is not iterable", [&](Handle h) {
            const Object& o = vm.arena().deref(h);
            const ValueKind k = o.kind();
            if (!generic) {
                if (k == ValueKind::Float) { isFloat = true; f += static_cast<const FloatVal&>(o).value(); return true; }
                if (k == ValueKind::Integer) {
                    const int64_t v = static_cast<const IntVal&>(o).value();
                    addInteger(v);
                    f += static_cast<double>(v);
                    return true;
                }
                if (k == ValueKind::Instance) {
                    // First non-scalar numeric (BigInt/Complex/user `_add_`): fold the accumulated scalar
                    // INTO it (the native type must be on the LEFT — arithmetic dispatches on the left
                    // operand and reals coerce to it).
                    generic = true;
                    gRoots[1] = scalarHandle();   // root the fresh scalar across the add (h is rooted by streamIterate)
                    gRoots[0] = applyBinaryOp(vm, BinOp::Add, h, gRoots[1]);
                    gRoots[1] = Handle{};
                    return true;
                }
                throw KiritoError("sum expects numbers");   // String/List/Bytes/… — preserve the contract
            }
            // generic mode: fold numbers and numeric value types; reject everything else the same way.
            if (k == ValueKind::Float || k == ValueKind::Integer || k == ValueKind::Instance) {
                gRoots[0] = applyBinaryOp(vm, BinOp::Add, gRoots[0], h);   // acc (native) + element
                return true;
            }
            throw KiritoError("sum expects numbers");
        });
        return generic ? gRoots[0] : scalarHandle();
    });
    // min/max are variadic (a single iterable, or several positional values) and accept the keyword
    // options `key` (a function producing the comparison key) and `default` (returned for an empty
    // single-iterable, else an empty sequence throws). inspect shows them as
    // variadic (...). who = "min"/"max".
    auto extremum = [](KiritoVM& vm, std::span<const Handle> a, std::span<const NamedArg> named,
                       bool wantMax, const char* who) -> Handle {
        Handle keyFn{};
        bool hasKey = false, hasDefault = false;
        Handle defaultVal{};
        for (const auto& na : named) {
            if (na.name == "key") { keyFn = na.value; hasKey = vm.arena().deref(keyFn).kind() != ValueKind::None; }
            else if (na.name == "default") { defaultVal = na.value; hasDefault = true; }
            else throw KiritoError(std::string(who) + "() got an unexpected keyword argument '" + na.name + "'");
        }
        auto keyOf = [&](Handle h) -> Handle {
            if (!hasKey) return h;
            std::array<Handle, 1> args{h};
            return vm.arena().deref(keyFn).call(vm, args);
        };
        // Fold to the best element without materializing (a lazy single-iterable streams). streamIterate
        // roots each element only during its own callback, so the best pair needs roots of its own.
        AuxRoots<3> roots(vm);
        Handle &best = roots[0], &bestKey = roots[1], &key = roots[2];
        bool has = false;
        auto consider = [&](Handle h) {
            key = keyOf(h);
            if (has && !extremumReplaces(vm, bestKey, key, wantMax)) return;
            best = h;
            bestKey = key;
            has = true;
        };
        if (a.empty()) throw KiritoError(std::string(who) + "() expected at least 1 argument, got 0");
        if (hasDefault && a.size() > 1)
            throw KiritoError(std::string(who) + "() default applies only to a single iterable, not to " +
                              std::to_string(a.size()) + " arguments");
        if (a.size() == 1) {
            std::string err = std::string(who) + "() argument is not iterable";
            streamIterate(vm, a[0], err.c_str(), [&](Handle h) { consider(h); return true; });
        } else {
            for (Handle h : a) consider(h);
        }
        if (!has) {
            if (hasDefault) return defaultVal;
            throw KiritoError(emptyExtremumError(wantMax));
        }
        return best;
    };
    g.define(arena(), "min", alloc(std::make_unique<NativeFunction>("min",
        NativeFnKw([extremum](KiritoVM& vm, std::span<const Handle> a, std::span<const NamedArg> n) {
            return extremum(vm, a, n, false, "min"); }))));
    g.define(arena(), "max", alloc(std::make_unique<NativeFunction>("max",
        NativeFnKw([extremum](KiritoVM& vm, std::span<const Handle> a, std::span<const NamedArg> n) {
            return extremum(vm, a, n, true, "max"); }))));
    defSig("sorted", {{"iterable"}, {"key", "", none()}, {"reverse", "Bool", makeBool(false)}}, "List",
           [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // sorted(iterable[, key][, reverse]) -> a new STABLE-sorted List.
        RootScope rs(vm);
        Handle keyFn{};
        bool hasKey = false, reverse = false;
        if (a.size() > 1 && vm.arena().deref(a[1]).kind() != ValueKind::None) { keyFn = a[1]; hasKey = true; }
        if (a.size() > 2) reverse = vm.arena().deref(a[2]).truthy();
        auto items = rootedIterate(vm, a[0], rs, "sorted() argument is not iterable");
        std::vector<Handle> keys;
        if (hasKey)
            for (Handle h : items) {
                std::array<Handle, 1> args{h};
                keys.push_back(rs.add(vm.arena().deref(keyFn).call(vm, args)));
            }
        auto list = std::make_unique<ListVal>();
        list->elems = sortByKeys(vm, items, hasKey ? keys : items, reverse);
        return vm.alloc(std::move(list));
    });
    defSig("enumerate", {{"iterable"}, {"start", "", makeInt(0)}}, "Iterator", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // Lazy: yields [index, value] pairs on demand (Python-style). The iterable is validated lazily
        // on first pull, not here — a non-iterable throws when iterated, as with map/filter/zip.
        int64_t i = 0;
        if (a.size() > 1) {
            const Object& so = vm.arena().deref(a[1]);
            if (so.kind() != ValueKind::Integer)
                throw KiritoError("enumerate() start must be an Integer, got " + so.typeName());
            i = static_cast<const IntVal&>(so).value();
        }
        return vm.alloc(std::make_unique<EnumerateVal>(a[0], i));
    });
    def("zip", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // Lazy: pulls one element from each source per step, ending at the shortest.
        std::vector<Handle> srcs(a.begin(), a.end());
        return vm.alloc(std::make_unique<ZipVal>(std::move(srcs)));
    });
    defSig("map", {{"function"}, {"iterable"}}, "Iterator", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // Lazy: applies `function` to each element on demand (Python-style).
        return vm.alloc(std::make_unique<MapVal>(a[0], a[1]));
    });
    defSig("filter", {{"function"}, {"iterable"}}, "Iterator", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // Lazy: yields each element whose `function` result is truthy (Python-style).
        return vm.alloc(std::make_unique<FilterVal>(a[0], a[1]));
    });
    defSig("iter", {{"iterable"}}, "Iterator", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // The explicit iterator over any iterable. Its main use is the iteration protocol: a class
        // returns `iter(<its backing collection>)` from `_iter_` (a bare List from `_iter_` is rejected).
        // Like map/filter, the view is re-iterable and streams a lazy source instead of materializing it.
        return vm.alloc(std::make_unique<IterVal>(a[0]));
    });
    defSig("type", {{"x"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        return vm.makeString(vm.arena().deref(a[0]).typeName());
    });
    defSig("id", {{"x"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // Identity of an object: its arena slot — stable and unique for a live object (interned
        // scalars share one). Lets reference/cycle-aware code (e.g. a serializer) detect aliasing.
        return vm.makeInt(static_cast<int64_t>(a[0].slot));
    });
    defSig("inspect", {{"x"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 1) throw KiritoError("inspect expected 1 argument");
        return vm.makeString(inspectValue(vm, a[0]));
    });
    defSig("format", {{"value"}, {"spec", "String", makeString("")}}, "String",
           [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // format(value[, spec]) -> String, applying a mini-format-spec. No spec == String().
        if (a.size() < 1 || a.size() > 2) throw KiritoError("format expected 1 or 2 arguments");
        std::string spec;
        if (a.size() == 2) {
            const Object& s = vm.arena().deref(a[1]);
            if (s.kind() != ValueKind::String) throw KiritoError("format spec must be a String");
            spec = static_cast<const StrVal&>(s).value();
        }
        // No spec == String(): route through stringify exactly like the f-string path
        // (bytecode_vm.hpp) so `format(2.0)` is `"2.0"`, not the `'g'`-lossy `"2"` that
        // applyFormatSpec's default would give (which doesn't round-trip a Float).
        if (spec.empty()) return vm.makeString(vm.stringify(a[0]));
        return vm.makeString(applyFormatSpec(vm, a[0], spec));
    });

    defSig("all", {{"iterable"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 1) throw KiritoError("all expected 1 argument");
        bool result = true;   // streams: short-circuits on the first falsy element (a user _bool_ may allocate)
        streamIterate(vm, a[0], "all expects an iterable",
                      [&](Handle h) { if (!vm.arena().deref(h).truthy()) { result = false; return false; } return true; });
        return vm.makeBool(result);
    });
    defSig("any", {{"iterable"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 1) throw KiritoError("any expected 1 argument");
        bool result = false;  // streams: short-circuits on the first truthy element
        streamIterate(vm, a[0], "any expects an iterable",
                      [&](Handle h) { if (vm.arena().deref(h).truthy()) { result = true; return false; } return true; });
        return vm.makeBool(result);
    });
    defSig("reversed", {{"iterable"}}, "List", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 1) throw KiritoError("reversed expected 1 argument");
        RootScope rs(vm);
        auto items = rootedIterate(vm, a[0], rs, "reversed expects an iterable");
        auto out = std::make_unique<ListVal>();
        out->elems.assign(items.rbegin(), items.rend());
        return vm.alloc(std::move(out));
    });
    defSig("divmod", {{"a"}, {"b"}}, "List", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 2) throw KiritoError("divmod expected 2 arguments");
        RootScope rs(vm);
        Handle q = rs.add(numericBinary(vm, BinOp::FloorDiv, a[0], a[1]));
        Handle r = rs.add(numericBinary(vm, BinOp::Mod, a[0], a[1]));
        auto pair = std::make_unique<ListVal>();
        pair->elems.push_back(q);
        pair->elems.push_back(r);
        return vm.alloc(std::move(pair));
    });
    defSig("isinstance", {{"value"}, {"type"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 2) throw KiritoError("isinstance expected 2 arguments");
        // Second arg is a type: a class value, a built-in type constructor (Integer/Float/String/Bool/
        // Bytes/List/Set/Dict), or a String type-name. A class VALUE is matched by IDENTITY up the
        // class chain (so two same-named classes in different modules are distinct); a constructor or a
        // String type-name is matched by name. isInstanceOf is the single matcher shared with a typed
        // `catch`, so the two can never disagree.
        if (!isValidTypeSpec(vm, a[1]))
            throw KiritoError("isinstance second argument must be a class, a built-in type, or a type-name String");
        requireKnownTypeName(vm, a[1], "isinstance");
        return vm.makeBool(isInstanceOf(vm, a[0], a[1]));
    });
    defSig("hasattr", {{"obj"}, {"name", "String"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // hasattr(obj, name) -> does `obj.name` resolve to an attribute or method? True even when the
        // value is None (an attribute set to None still exists); False when the name is absent. Works
        // uniformly across every value: instances, classes, native/`.ki` modules, the built-in types
        // (Integer/String/List/... and their methods), and native objects.
        if (a.size() != 2) throw KiritoError("hasattr expected 2 arguments");
        const Object& n = vm.arena().deref(a[1]);
        if (n.kind() != ValueKind::String) throw KiritoError("hasattr: name (2nd argument) must be a String");
        std::string name = static_cast<const StrVal&>(n).value();   // copy: getAttr may allocate
        // Existence, not accessibility: probe the object's own attribute/method protocol slot, which
        // does NOT enforce privacy (that check lives in evalMemberGet, not here) — so a private member
        // reports as existing. getAttr runs no user code and has no side effects for any Kirito type,
        // so catching its throw is a clean "no such member" test.
        try {
            (void)vm.arena().deref(a[0]).getAttr(vm, a[0], name);
            return vm.makeBool(true);
        } catch (const std::exception&) {
            // Any failure to resolve the member is "does not exist" -> False. Catch std::exception,
            // not just KiritoError, so a native getAttr that throws a plain std::exception (crossing
            // the C++ boundary like a bare `catch` would absorb) reports absence instead of escaping.
            return vm.makeBool(false);
        }
    });
    defSig("ord", {{"char", "String"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 1) throw KiritoError("ord expected 1 argument");
        const Object& o = vm.arena().deref(a[0]);
        if (o.kind() != ValueKind::String) throw KiritoError("ord expects a String");
        const std::string& s = static_cast<const StrVal&>(o).value();
        if (utf8Length(s) != 1) throw KiritoError("ord expects a single character");
        return vm.makeInt(static_cast<int64_t>(utf8DecodeAt(s, 0)));
    });
    defSig("chr", {{"codepoint", "Integer"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        if (a.size() != 1) throw KiritoError("chr expected 1 argument");
        const Object& o = vm.arena().deref(a[0]);
        if (o.kind() != ValueKind::Integer) throw KiritoError("chr expects an Integer");
        int64_t cp = static_cast<const IntVal&>(o).value();
        if (cp < 0 || cp > 0x10FFFF) throw KiritoError("chr argument out of Unicode range");
        if (cp >= 0xD800 && cp <= 0xDFFF)
            throw KiritoError("chr argument is a UTF-16 surrogate (not a valid scalar code point)");
        std::string s;
        utf8Encode(static_cast<unsigned>(cp), s);
        return vm.makeString(s);
    });
    auto radix = [](KiritoVM& vm, std::span<const Handle> a, int base, const char* prefix,
                    const char* name) -> Handle {
        if (a.size() != 1) throw KiritoError(std::string(name) + " expected 1 argument");
        const Object& o = vm.arena().deref(a[0]);
        if (o.kind() != ValueKind::Integer) throw KiritoError(std::string(name) + " expects an Integer");
        int64_t v = static_cast<const IntVal&>(o).value();
        bool neg = v < 0;
        uint64_t u = neg ? 0ull - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
        std::string digits;
        const char* alpha = "0123456789abcdef";
        if (u == 0) digits = "0";
        while (u) { digits += alpha[u % base]; u /= base; }
        std::reverse(digits.begin(), digits.end());
        return vm.makeString((neg ? "-" : "") + std::string(prefix) + digits);
    };
    defSig("bin", {{"n", "Integer"}}, "String", [radix](KiritoVM& vm, std::span<const Handle> a) { return radix(vm, a, 2, "0b", "bin"); });
    defSig("oct", {{"n", "Integer"}}, "String", [radix](KiritoVM& vm, std::span<const Handle> a) { return radix(vm, a, 8, "0o", "oct"); });
    defSig("hex", {{"n", "Integer"}}, "String", [radix](KiritoVM& vm, std::span<const Handle> a) { return radix(vm, a, 16, "0x", "hex"); });
    // --- bitwise integer ops (Kirito has no &/|/^/~/<</>> operators; these builtins fill that role
    //     on Integers, operating on the full 64-bit two's-complement value) ---
    auto bint = [](KiritoVM& vm, Handle h, const char* fn, const char* who) -> int64_t {
        const Object& o = vm.arena().deref(h);
        if (o.kind() != ValueKind::Integer) throw KiritoError(std::string(fn) + ": " + who + " must be an Integer");
        return static_cast<const IntVal&>(o).value();
    };
    defSig("bitand", {{"a", "Integer"}, {"b", "Integer"}}, "Integer", [bint](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        return vm.makeInt(bint(vm, a[0], "bitand", "a") & bint(vm, a[1], "bitand", "b"));
    });
    defSig("bitor", {{"a", "Integer"}, {"b", "Integer"}}, "Integer", [bint](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        return vm.makeInt(bint(vm, a[0], "bitor", "a") | bint(vm, a[1], "bitor", "b"));
    });
    defSig("bitxor", {{"a", "Integer"}, {"b", "Integer"}}, "Integer", [bint](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        return vm.makeInt(bint(vm, a[0], "bitxor", "a") ^ bint(vm, a[1], "bitxor", "b"));
    });
    defSig("bitnot", {{"a", "Integer"}}, "Integer", [bint](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        return vm.makeInt(~bint(vm, a[0], "bitnot", "a"));  // ~a == -(a) - 1
    });
    defSig("shl", {{"a", "Integer"}, {"n", "Integer"}}, "Integer", [bint](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        int64_t x = bint(vm, a[0], "shl", "a"), n = bint(vm, a[1], "shl", "n");
        if (n < 0) throw KiritoError("shl: negative shift count");
        if (n >= 64) return vm.makeInt(0);  // all bits shifted out
        return vm.makeInt(static_cast<int64_t>(static_cast<uint64_t>(x) << n));  // wraps, no signed UB
    });
    defSig("shr", {{"a", "Integer"}, {"n", "Integer"}}, "Integer", [bint](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        int64_t x = bint(vm, a[0], "shr", "a"), n = bint(vm, a[1], "shr", "n");
        if (n < 0) throw KiritoError("shr: negative shift count");
        if (n >= 64) return vm.makeInt(x < 0 ? -1 : 0);  // arithmetic (sign-filling) shift
        return vm.makeInt(x >> n);  // C++20 guarantees arithmetic right shift for signed types
    });
    defSig("pow", {{"base"}, {"exp"}, {"mod", "", none()}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        // pow(base, exp) -> base**exp; pow(base, exp, mod) -> modular exponentiation. A None mod
        // (the default) means the plain two-argument form.
        if (a.size() < 3 || vm.arena().deref(a[2]).kind() == ValueKind::None)
            return numericBinary(vm, BinOp::Pow, a[0], a[1]);
        {
            // pow(base, exp, mod): modular exponentiation over non-negative Integers.
            auto geti = [&](Handle h, const char* w) {
                const Object& o = vm.arena().deref(h);
                if (o.kind() != ValueKind::Integer) throw KiritoError(std::string("pow ") + w + " must be Integer with 3 args");
                return static_cast<const IntVal&>(o).value();
            };
            int64_t base = geti(a[0], "base"), exp = geti(a[1], "exp"), mod = geti(a[2], "mod");
            if (exp < 0) throw KiritoError("pow exponent must be non-negative with a modulus");
            if (mod == 0) throw KiritoError("pow modulus must be non-zero");
            // A negative modulus would make `((base % mod) + mod) % mod` produce a silently-wrong
            // residue (C++ truncated `%` vs Kirito's floor `%`); reject it (docs scope this to
            // non-negative Integers) instead of returning a misleading number.
            if (mod < 0) throw KiritoError("pow modulus must be positive");
            // Every product needs an exact 128-bit intermediate, or a modulus above 2^32 corrupts silently.
            const uint64_t m = static_cast<uint64_t>(mod);
            const int64_t reduced = base % mod;
            uint64_t result = 1 % m, b = static_cast<uint64_t>(reduced < 0 ? reduced + mod : reduced);
            while (exp > 0) {
                if (exp & 1) result = wide::mulMod(result, b, m);
                b = wide::mulMod(b, b, m);
                exp >>= 1;
            }
            return vm.makeInt(static_cast<int64_t>(result));
        }
    });
}

// Register the bundled standard-library modules. Each line is a one-liner; a third party adds
// their own module exactly the same way: #include the module's header, then vm.install<T>().
inline void KiritoVM::installStandardLibrary() {
    install<IoModule>();
    install<PathModule>();
    install<MathModule>();
    install<RandomModule>();
    install<MatrixModule>();
    install<ComplexModule>();
    install<TensorModule>();
    install<JsonModule>();
    install<NetModule>();
    install<SerializeModule>();
    install<SysModule>();
    install<TimeModule>();
    install<DumpModule>();
    install<ZlibModule>();
    install<GzipModule>();
    install<HashModule>();
    install<CryptoModule>();
    install<IntModule>();
    install<RegexModule>();

    // Modules authored in Kirito and frozen into the binary (see stdlib_kimodules.hpp).
    registerSourceModule("itertools", kimod::itertools);
    registerSourceModule("functools", kimod::functools);
    registerSourceModule("collections", kimod::collections);
    registerSourceModule("statistics", kimod::statistics);
    registerSourceModule("string", kimod::string_mod);
    registerSourceModule("textwrap", kimod::textwrap);
    registerSourceModule("base64", kimod::base64);
    registerSourceModule("csv", kimod::csv);
    registerSourceModule("tabular", kimod::tabular);
    registerSourceModule("xml", kimod::xml);
    registerSourceModule("heapq", kimod::heapq);
    registerSourceModule("bisect", kimod::bisect);
    registerSourceModule("copy", kimod::copy_mod);
    registerSourceModule("enum", kimod::enum_mod);
    registerSourceModule("tee", kimod::tee);
    registerSourceModule("arg", kimod::arg);
    registerSourceModule("semver", kimod::semver);
}

inline void KiritoVM::retainChunk(std::unique_ptr<ast::Program> chunk) {
    chunks_.push_back(std::move(chunk));
}

inline KiritoVM::~KiritoVM() {
    for (KiritoVM** link = &activeHead_; *link; link = &(*link)->olderActive_)
        if (*link == this) { *link = olderActive_; break; }
}

// The text of an uncaught thrown value for the error report. A `_str_` that fails must not take the report's location
// and traceback with it, so its failure becomes part of the text instead.
inline std::string describeUncaught(KiritoVM& vm, Handle value) {
    try {
        return vm.stringify(value);
    } catch (const KiritoError& e) {
        return "<" + vm.arena().deref(value).typeName() + " object> (its _str_ failed: " + e.message() + ")";
    } catch (const KiritoThrow&) {
        return "<" + vm.arena().deref(value).typeName() + " object> (its _str_ threw a value)";
    }
}

inline Handle KiritoVM::evalIn(std::string_view source, Handle scope, std::string_view chunkName,
                              bool indexTopLevel, std::string_view moduleName) {
    requireStackForSource();
    try {
        // functions defined here carry this file and module
        ChunkFileScope chunkScope(*this, internChunkName(chunkName), internChunkName(moduleName));
        Lexer lexer(source);
        auto toks = lexer.tokenize();
        Parser parser(std::move(toks), lexer.source());  // source -> functions/classes capture their text
        auto prog = std::make_unique<ast::Program>(parser.parseProgram());
        const ast::Program& program = *prog;
        retainChunk(std::move(prog));  // keep the AST alive for the VM's lifetime (closures)
        if (!chunkName.empty()) programByFile_[std::string(chunkName)] = &program;  // for parallel.spawn span lookup
        Resolver(*this).resolve(program, scope, indexTopLevel);  // compile-time: every name must resolve, else NameError
        try {
            return runBytecodeBody(*this, scope, program.stmts, Handle{}, /*hasOwner=*/false,
                                   /*isFunction=*/false);
        } catch (const KiritoError&) {
            // KiritoError IS-A KiritoThrow — this pass-through keeps a C++-side error going
            // straight to the outer handler instead of the KiritoThrow arm below (which would
            // deref a Handle{} into stringify).
            throw;
        } catch (const KiritoThrow& t) {
            KiritoError err("uncaught exception: " + describeUncaught(*this, t.value), t.span);
            err.file = t.file;  // the defining chunk of the function that threw, if it escaped one
            err.traceback = t.traceback;  // carry the call chain so the CLI can print a traceback
            throw err;
        }
    } catch (KiritoError& e) {
        if (e.file.empty() && !chunkName.empty()) e.file = std::string(chunkName);
        throw;
    }
}

// A module/file scope under global, pre-bound with the per-file `arglist` and `argmain`. The
// command-line arguments belong to the program that was run, so `arglist` holds them only in a
// directly-run file (isMain); an imported module gets `argmain` False and an EMPTY `arglist`.
inline Handle KiritoVM::newModuleScope(bool isMain) {
    Handle scope = newScope(global_);
    RootScope rs(*this);
    rs.add(scope);
    Handle args;
    if (isMain) {
        if (!arglist_.slot) arglist_ = alloc(std::make_unique<ListVal>());  // default: no arguments
        args = arglist_;
    } else {
        args = alloc(std::make_unique<ListVal>());  // imported modules don't see the program's args
    }
    auto& env = static_cast<EnvValue&>(arena_.deref(scope));
    env.define(arena(), "arglist", args);
    env.define(arena(), "argmain", makeBool(isMain));
    return scope;
}

// Set the command-line arguments (called once by the embedder). They become the `arglist` bound in
// every module scope thereafter.
inline void KiritoVM::setArgs(const std::vector<std::string>& args) {
    RootScope rs(*this);
    auto list = std::make_unique<ListVal>();
    for (const auto& a : args) list->elems.push_back(rs.add(makeString(a)));
    arglist_ = alloc(std::move(list));
}

inline Handle KiritoVM::runSource(std::string_view source, std::string_view chunkName) {
    // A directly-run file is a genuine module scope: index its top-level bindings (LoadVar).
    return evalIn(source, newModuleScope(/*isMain=*/true), chunkName, /*indexTopLevel=*/true);
}

inline Handle KiritoVM::runRepl(std::string_view source) {
    if (!replScopeReady_) {
        replScope_ = newModuleScope(/*isMain=*/true);
        replScopeReady_ = true;
    }
    // The REPL's persistent scope is a genuine module scope treated exactly like a run file: it only
    // ever grows by append, so each line's top-level bindings keep stable slots and references to them
    // (including from closures defined on an earlier line) compile to direct LoadVar/AssignVar. The
    // resolver re-seeds its index map from the live scope each line, so cross-line names resolve.
    return evalIn(source, replScope_, {}, /*indexTopLevel=*/true);
}

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
