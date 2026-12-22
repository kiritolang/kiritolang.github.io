#ifndef KIRITO_STDLIB_BITS_HPP
#define KIRITO_STDLIB_BITS_HPP

// The `bits` module: fixed-width two's-complement integers that wrap, the deliberate home of modular
// machine arithmetic now that Integer overflow throws. A type factory `bits.Bits(width, signed)` makes a
// `BitsType` (u8, i12, u4096, ...; widths 1 to 65536); calling the type makes a `Bits` value of it.
//
// Values of one kind combine with each other and with an exact Integer/BigInt in the kind's range; they
// never mix kinds or take a Bool/Float silently (`cast` and `wrap` are the explicit conversions). Like
// BigInt, a Bits must be the LEFT operand of arithmetic and ordering (Kirito has no reflected operators);
// `==`/`!=` work from either side and agree with hashing across Integer, BigInt and integral Float.
//
// Complexity: a pattern of up to 64 bits is one machine word and every operation is O(1). Wider patterns
// hold n = ceil(width / 64) <= 1024 words: add/sub, bitwise, shifts and rotations are O(n); multiplication
// is truncated schoolbook O(n^2); `**` takes O(log e) multiplications; `//`, `%`, decimal text and BigInt
// conversion go through bigint::Big (its long division and radix conversion, quadratic in the width).

#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bytes.hpp"
#include "collections.hpp"
#include "native.hpp"
#include "stdlib_int.hpp"
#include "wide_int.hpp"

namespace kirito {

namespace bits {

inline constexpr uint32_t kMaxWidth = 65536;

// The identity of a Bits type. Invariant: 1 <= width <= kMaxWidth (checked by makeKind at every entry).
struct Kind {
    uint32_t width;
    bool isSigned;
    std::string name() const { return (isSigned ? "i" : "u") + std::to_string(width); }
    friend bool operator==(const Kind&, const Kind&) = default;
};

// A `width`-bit two's-complement pattern in 64-bit words, least significant first. Class invariant: the
// bits above `width` are 0 (every operation ends in mask()). Up to 64 bits it is one inline word.
class Pattern {
public:
    static Pattern zero(uint32_t width) { return Pattern(width); }
    static Pattern one(uint32_t width) {
        Pattern p(width);
        p.wordsMut()[0] = 1;
        return p;
    }
    // v mod 2**width: the low words of |v|, negated in the width when v < 0.
    static Pattern fromBig(const bigint::Big& v, uint32_t width) {
        Pattern p(width);
        auto out = p.wordsMut();
        const std::size_t limbs = std::min(v.mag.size(), out.size() * 2);
        for (std::size_t k = 0; k < limbs; ++k)
            out[k / 2] |= static_cast<uint64_t>(v.mag[k]) << (32 * (k % 2));
        p.mask();
        return v.neg ? p.neg() : p;
    }
    bigint::Big toBig(bool isSigned) const {
        if (isSigned && bit(width_ - 1)) return bigint::negate(neg().unsignedBig());
        return unsignedBig();
    }

    uint32_t width() const { return width_; }
    // The bytes held outside the Pattern itself: the words of a width past 64 (see Object::nativeBytes).
    std::size_t heapBytes() const { return wide_.capacity() * sizeof(uint64_t); }
    std::span<const uint64_t> words() const {
        return width_ <= 64 ? std::span<const uint64_t>(&inline_, 1) : std::span<const uint64_t>(wide_);
    }
    bool bit(uint32_t i) const { return (words()[i / 64] >> (i % 64)) & 1u; }
    bool isZero() const {
        for (uint64_t w : words()) if (w) return false;
        return true;
    }

    Pattern add(const Pattern& o) const {
        Pattern r(width_);
        auto a = words(), b = o.words();
        auto out = r.wordsMut();
        uint64_t carry = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const uint64_t s = a[i] + carry;
            const uint64_t t = s + b[i];
            carry = static_cast<uint64_t>(s < carry) | static_cast<uint64_t>(t < s);
            out[i] = t;
        }
        r.mask();
        return r;
    }
    Pattern sub(const Pattern& o) const {
        Pattern r(width_);
        auto a = words(), b = o.words();
        auto out = r.wordsMut();
        uint64_t borrow = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const uint64_t d = a[i] - b[i];
            out[i] = d - borrow;
            borrow = static_cast<uint64_t>(a[i] < b[i]) | static_cast<uint64_t>(d < borrow);
        }
        r.mask();
        return r;
    }
    // Schoolbook, keeping only the low n words (the product mod 2**width): O(n^2) word products.
    Pattern mul(const Pattern& o) const {
        Pattern r(width_);
        auto a = words(), b = o.words();
        auto out = r.wordsMut();
        const std::size_t n = out.size();
        for (std::size_t i = 0; i < n; ++i) {
            if (a[i] == 0) continue;
            uint64_t carry = 0;
            for (std::size_t j = 0; i + j < n; ++j) {
                const wide::U128 p = wide::mulWide(a[i], b[j]);
                const uint64_t lo = p.lo + carry;
                uint64_t hi = p.hi + static_cast<uint64_t>(lo < carry);
                const uint64_t s = out[i + j] + lo;
                hi += static_cast<uint64_t>(s < lo);
                out[i + j] = s;
                carry = hi;
            }
        }
        r.mask();
        return r;
    }
    Pattern neg() const { return bitNot().add(one(width_)); }
    Pattern bitAnd(const Pattern& o) const { return combine(o, [](uint64_t x, uint64_t y) { return x & y; }); }
    Pattern bitOr(const Pattern& o) const { return combine(o, [](uint64_t x, uint64_t y) { return x | y; }); }
    Pattern bitXor(const Pattern& o) const { return combine(o, [](uint64_t x, uint64_t y) { return x ^ y; }); }
    Pattern bitNot() const {
        Pattern r(width_);
        auto a = words();
        auto out = r.wordsMut();
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = ~a[i];
        r.mask();
        return r;
    }
    Pattern shl(uint64_t n) const {
        Pattern r(width_);
        if (n >= width_) return r;
        auto a = words();
        auto out = r.wordsMut();
        const std::size_t ws = static_cast<std::size_t>(n / 64);
        const unsigned bs = static_cast<unsigned>(n % 64);
        for (std::size_t i = out.size(); i-- > ws;) {
            uint64_t v = a[i - ws] << bs;
            if (bs && i - ws >= 1) v |= a[i - ws - 1] >> (64 - bs);
            out[i] = v;
        }
        r.mask();
        return r;
    }
    Pattern lshr(uint64_t n) const {
        Pattern r(width_);
        if (n >= width_) return r;
        auto a = words();
        auto out = r.wordsMut();
        const std::size_t ws = static_cast<std::size_t>(n / 64);
        const unsigned bs = static_cast<unsigned>(n % 64);
        for (std::size_t i = 0; i + ws < out.size(); ++i) {
            uint64_t v = a[i + ws] >> bs;
            if (bs && i + ws + 1 < out.size()) v |= a[i + ws + 1] << (64 - bs);
            out[i] = v;
        }
        return r;
    }
    // Shift right filling with the sign bit (bit width-1).
    Pattern ashr(uint64_t n) const {
        if (!bit(width_ - 1)) return lshr(n);
        const Pattern ones = zero(width_).bitNot();
        if (n >= width_) return ones;
        return lshr(n).bitOr(ones.shl(width_ - n));
    }
    Pattern rotl(uint64_t n) const {
        const uint64_t k = n % width_;
        if (k == 0) return *this;
        return shl(k).bitOr(lshr(width_ - k));
    }
    Pattern rotr(uint64_t n) const {
        const uint64_t k = n % width_;
        if (k == 0) return *this;
        return rotl(width_ - k);
    }
    // Square-and-multiply: O(log e) multiplications, all mod 2**width.
    Pattern pow(uint64_t e) const {
        Pattern result = one(width_), base = *this;
        while (e) {
            if (e & 1) result = result.mul(base);
            e >>= 1;
            if (e) base = base.mul(base);
        }
        return result;
    }
    // Truncate to, or extend to, `width` bits; extension copies the sign bit when `signExtend`.
    Pattern resize(uint32_t width, bool signExtend) const {
        Pattern r(width);
        auto a = words();
        auto out = r.wordsMut();
        for (std::size_t i = 0; i < std::min(a.size(), out.size()); ++i) out[i] = a[i];
        if (width > width_ && signExtend && bit(width_ - 1)) {
            const std::size_t top = width_ / 64;
            if (width_ % 64) out[top] |= ~uint64_t(0) << (width_ % 64);
            for (std::size_t i = top + (width_ % 64 ? 1 : 0); i < out.size(); ++i) out[i] = ~uint64_t(0);
        }
        r.mask();
        return r;
    }
    uint32_t popcount() const {
        uint32_t c = 0;
        for (uint64_t w : words()) c += static_cast<uint32_t>(std::popcount(w));
        return c;
    }
    uint32_t clz() const {
        auto a = words();
        for (std::size_t i = a.size(); i-- > 0;)
            if (a[i]) return width_ - static_cast<uint32_t>(i * 64 + 64 - static_cast<std::size_t>(std::countl_zero(a[i])));
        return width_;
    }
    uint32_t ctz() const {
        auto a = words();
        for (std::size_t i = 0; i < a.size(); ++i)
            if (a[i]) return static_cast<uint32_t>(i * 64 + static_cast<std::size_t>(std::countr_zero(a[i])));
        return width_;
    }
    // Precondition for both: equal widths.
    int compareUnsigned(const Pattern& o) const {
        auto a = words(), b = o.words();
        for (std::size_t i = a.size(); i-- > 0;)
            if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
        return 0;
    }
    int compareSigned(const Pattern& o) const {
        const bool sa = bit(width_ - 1), sb = o.bit(width_ - 1);
        if (sa != sb) return sa ? -1 : 1;
        return compareUnsigned(o);
    }

private:
    explicit Pattern(uint32_t width) : width_(width) {
        if (width > 64) wide_.assign((width + 63) / 64, 0);
    }
    std::span<uint64_t> wordsMut() {
        return width_ <= 64 ? std::span<uint64_t>(&inline_, 1) : std::span<uint64_t>(wide_);
    }
    void mask() {
        if (const uint32_t r = width_ % 64) wordsMut().back() &= (uint64_t(1) << r) - 1;
    }
    template <class Op>
    Pattern combine(const Pattern& o, Op op) const {
        Pattern r(width_);
        auto a = words(), b = o.words();
        auto out = r.wordsMut();
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = op(a[i], b[i]);
        return r;
    }
    bigint::Big unsignedBig() const {
        bigint::Big v;
        for (uint64_t w : words()) {
            v.mag.push_back(static_cast<uint32_t>(w));
            v.mag.push_back(static_cast<uint32_t>(w >> 32));
        }
        v.trim();
        return v;
    }

    uint32_t width_;
    uint64_t inline_ = 0;          // width <= 64
    std::vector<uint64_t> wide_;   // width > 64: ceil(width / 64) words
};

// The single validator of a requested width/signedness (module boundary).
inline Kind makeKind(int64_t width, bool isSigned, const char* who) {
    if (width < 1 || width > static_cast<int64_t>(kMaxWidth))
        throw KiritoError(std::string(who) + ": width must be between 1 and 65536, got " + std::to_string(width));
    return Kind{static_cast<uint32_t>(width), isSigned};
}

// Is the exact value `v` representable in `k`?  Unsigned: 0 <= v < 2**w; signed: -2**(w-1) <= v < 2**(w-1).
inline bool inRange(const bigint::Big& v, const Kind& k) {
    if (!k.isSigned) return !v.neg && bigint::bitLength(v) <= k.width;
    if (!v.neg) return bigint::bitLength(v) <= k.width - 1;
    return bigint::bitLength(bigint::sub(bigint::negate(v), bigint::fromInt64(1))) <= k.width - 1;
}

inline Pattern minPattern(const Kind& k) {
    return k.isSigned ? Pattern::one(k.width).shl(k.width - 1) : Pattern::zero(k.width);
}
inline Pattern maxPattern(const Kind& k) { return minPattern(k).bitNot(); }

// "0 to 255" for a kind of up to 64 bits; "-2**127 to 2**127 - 1" beyond, where decimal would be unreadable.
inline std::string rangeText(const Kind& k) {
    if (k.width <= 64)
        return bigint::toString(minPattern(k).toBig(k.isSigned)) + " to " +
               bigint::toString(maxPattern(k).toBig(k.isSigned));
    const std::string top = std::to_string(k.isSigned ? k.width - 1 : k.width);
    return (k.isSigned ? "-2**" + top : std::string("0")) + " to 2**" + top + " - 1";
}

// Exact three-way comparison of an integer with a Float; 2 when the Float is NaN (unordered).
inline int compareWithFloat(const bigint::Big& v, double f) {
    if (std::isnan(f)) return 2;
    if (std::isinf(f)) return f > 0 ? -1 : 1;
    const double fl = std::floor(f);
    bigint::Big whole;
    if (doubleFitsInt64(fl)) {
        whole = bigint::fromInt64(static_cast<int64_t>(fl));
    } else {   // |f| >= 2**63: an integer m * 2**e with a 53-bit m and e > 0, built exactly
        int e = 0;
        const double m = std::frexp(std::fabs(fl), &e);
        whole.mag = bigint::shiftedLeft(bigint::fromU64(static_cast<uint64_t>(std::ldexp(m, 53))).mag,
                                        static_cast<std::size_t>(e - 53));
        whole.trim();
        whole.neg = fl < 0;
    }
    const int c = bigint::cmp(v, whole);
    if (c != 0 || fl == f) return c;
    return -1;   // v == floor(f) < f
}

}  // namespace bits

class BitsTypeVal : public NativeClass<BitsTypeVal> {
public:
    static constexpr const char* kTypeName = "BitsType";
    bits::Kind kind;
    bool initialized_ = false;   // guards _setstate_: an established (hashable) type never changes

    BitsTypeVal() : kind{1, false} {}   // empty shell for serialize/dump reconstruction
    explicit BitsTypeVal(bits::Kind k) : kind(k), initialized_(true) {}

    std::string serialTypeName() const override { return "bits.BitsType"; }
    std::string str(StringifyCtx&) const override { return kind.name(); }
    bool hashable() const override { return true; }
    HashValue hash() const override { return hashmix::hashInt(int64_t(kind.width) * 2 + (kind.isSigned ? 1 : 0)); }
    bool equals(const ObjectArena&, const Object& other) const override {
        const auto* t = dynamic_cast<const BitsTypeVal*>(&other);
        return t && t->kind == kind;
    }
    std::vector<std::string> inspectMembers() const override {
        return {"(value) -> Bits", "wrap(value) -> Bits", "frombytes(b: Bytes, order: String = \"little\") -> Bits",
                "fromhex(s: String) -> Bits", "width: Integer", "signed: Bool", "size: Integer",
                "min: [Integer, BigInt]", "max: [Integer, BigInt]", "name: String"};
    }
    Handle call(KiritoVM& vm, std::span<const Handle> args) override;
    Handle callKw(KiritoVM& vm, std::span<const Handle> args, std::span<const NamedArg> named) override {
        if (named.empty()) return call(vm, args);
        if (args.size() > 1) throwTooManyPositional(kind.name(), 1, args.size());
        return call(vm, bindKeywordSlots(vm, kind.name(), {"value"}, 1, args, named));
    }
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
};

class BitsVal : public NativeClass<BitsVal> {
public:
    static constexpr const char* kTypeName = "Bits";
    bits::Kind kind;
    bits::Pattern pattern;
    bool initialized_ = false;   // guards _setstate_: an established (hashable) value never changes

    BitsVal() : kind{1, false}, pattern(bits::Pattern::zero(1)) {}   // empty shell for serialize/dump
    BitsVal(bits::Kind k, bits::Pattern p) : kind(k), pattern(std::move(p)), initialized_(true) {}

    bigint::Big value() const { return pattern.toBig(kind.isSigned); }

    std::string serialTypeName() const override { return "bits.Bits"; }
    std::size_t nativeBytes() const override { return pattern.heapBytes(); }
    bool truthy() const override { return !pattern.isZero(); }
    std::string str(StringifyCtx&) const override { return bigint::toString(value()); }
    bool hashable() const override { return true; }
    HashValue hash() const override { return bigint::hashValue(value()); }
    bool equals(const ObjectArena&, const Object& other) const override;
    std::vector<std::string> inspectMembers() const override {
        return {"type: BitsType", "toint() -> Integer", "tobig() -> BigInt", "cast(t: BitsType) -> Bits",
                "bit(i: Integer) -> Bool", "withbit(i: Integer, on: Bool) -> Bits",
                "field(lo: Integer, width: Integer) -> Bits", "tobytes(order: String = \"little\") -> Bytes",
                "hex() -> String", "bin() -> String"};
    }
    Handle binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) override;
    Handle unary(KiritoVM& vm, UnOp op, Handle self) override;
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
};

namespace bits {

inline Handle make(KiritoVM& vm, const Kind& k, Pattern p) {
    return vm.alloc(std::make_unique<BitsVal>(k, std::move(p)));
}
inline Handle makeType(KiritoVM& vm, const Kind& k) { return vm.alloc(std::make_unique<BitsTypeVal>(k)); }
// An exact integer as the Kirito number that holds it: Integer when it fits, else BigInt.
inline Handle makeNumber(KiritoVM& vm, const bigint::Big& v) {
    int64_t small;
    if (bigint::toInt64(v, small)) return vm.makeInt(small);
    return bigint::make(vm, v);
}
inline const BitsVal* asBits(KiritoVM& vm, Handle h) { return dynamic_cast<const BitsVal*>(&vm.arena().deref(h)); }

// The exact value of an Integer or BigInt; nullopt for anything else (Bool and Float included).
inline std::optional<bigint::Big> exactInteger(KiritoVM& vm, Handle h) {
    const Object& o = vm.arena().deref(h);
    if (o.kind() == ValueKind::Integer) return bigint::fromInt64(static_cast<const IntVal&>(o).value());
    if (const auto* b = dynamic_cast<const BigIntVal*>(&o)) return b->val;
    return std::nullopt;
}

[[noreturn]] inline void throwOutOfRange(const std::string& who, const bigint::Big& v, const Kind& k) {
    const std::string text = bigint::toString(v);
    throw KiritoError(who + ": " + text + " is out of the range of " + k.name() + " (" + rangeText(k) + "); use " +
                      k.name() + ".wrap(" + text + ")");
}
inline Pattern checkedPattern(const std::string& who, const bigint::Big& v, const Kind& k) {
    if (!inRange(v, k)) throwOutOfRange(who, v, k);
    return Pattern::fromBig(v, k.width);
}

// The pattern of an operand combined with a value of kind `k`: a Bits of that kind, or an Integer/BigInt
// in its range. `who` prefixes the message ("bits" for operators, the function name otherwise).
inline Pattern operandPattern(KiritoVM& vm, Handle h, const Kind& k, const std::string& who) {
    if (const BitsVal* b = asBits(vm, h)) {
        if (b->kind != k)
            throw KiritoError(who + ": cannot combine " + k.name() + " and " + b->kind.name() + "; convert one with cast");
        return b->pattern;
    }
    if (auto v = exactInteger(vm, h)) return checkedPattern(who, *v, k);
    throw KiritoError(who + ": cannot use " + vm.arena().deref(h).typeName() + " as a " + k.name() + " operand");
}

// The exact value of anything a Bits orders against; nullopt for a Float (compared separately) or other.
inline std::optional<bigint::Big> comparableInteger(KiritoVM& vm, Handle h) {
    if (const BitsVal* b = asBits(vm, h)) return b->value();
    return exactInteger(vm, h);
}

inline uint64_t shiftCount(KiritoVM& vm, Handle h, const std::string& who) {
    const Object& o = vm.arena().deref(h);
    if (o.kind() != ValueKind::Integer) throw KiritoError(who + ": n must be an Integer");
    const int64_t n = static_cast<const IntVal&>(o).value();
    if (n < 0) throw KiritoError(who + ": negative shift count");
    return static_cast<uint64_t>(n);
}

inline const BitsVal& requireBits(KiritoVM& vm, Handle h, const char* who, const char* param) {
    if (const BitsVal* b = asBits(vm, h)) return *b;
    throw KiritoError(std::string(who) + ": " + param + " must be a Bits");
}

inline const Kind& requireType(KiritoVM& vm, Handle h, const char* who) {
    if (const auto* t = dynamic_cast<const BitsTypeVal*>(&vm.arena().deref(h))) return t->kind;
    throw KiritoError(std::string(who) + ": expects a BitsType, got " + vm.arena().deref(h).typeName());
}

inline int64_t intArg(KiritoVM& vm, Handle h, const std::string& who, const char* param) {
    const Object& o = vm.arena().deref(h);
    if (o.kind() != ValueKind::Integer) throw KiritoError(who + ": " + param + " must be an Integer");
    return static_cast<const IntVal&>(o).value();
}

inline bool byteOrderIsBig(KiritoVM& vm, Handle h, const std::string& who) {
    const Object& o = vm.arena().deref(h);
    const std::string* s = o.kind() == ValueKind::String ? &static_cast<const StrVal&>(o).value() : nullptr;
    if (s && *s == "little") return false;
    if (s && *s == "big") return true;
    throw KiritoError(who + ": order must be \"little\" or \"big\"");
}

inline uint32_t byteSize(const Kind& k) { return (k.width + 7) / 8; }

// The T.size bytes of `p` (the padding bits of the top byte are the sign extension for a signed kind).
inline std::string toBytes(const Pattern& p, const Kind& k, bool bigEndian) {
    const uint32_t size = byteSize(k);
    const Pattern full = p.resize(size * 8, k.isSigned);
    std::string out(size, '\0');
    auto w = full.words();
    for (uint32_t i = 0; i < size; ++i) out[i] = static_cast<char>((w[i / 8] >> (8 * (i % 8))) & 0xffu);
    if (bigEndian) std::reverse(out.begin(), out.end());
    return out;
}

// Exactly T.size bytes; the padding bits must be 0 (unsigned) or copies of the sign bit (signed), i.e. the
// bytes must be what toBytes produces for some value — otherwise they are not a T and throw.
inline Pattern fromBytes(std::string bytes, const Kind& k, bool bigEndian, const std::string& who) {
    const uint32_t size = byteSize(k);
    if (bytes.size() != size)
        throw KiritoError(who + ": expects " + std::to_string(size) + " byte(s), got " + std::to_string(bytes.size()));
    if (bigEndian) std::reverse(bytes.begin(), bytes.end());
    bigint::Big v;
    for (std::size_t i = 0; i < bytes.size(); i += 4) {
        uint32_t limb = 0;
        for (std::size_t j = 0; j < 4 && i + j < bytes.size(); ++j)
            limb |= static_cast<uint32_t>(static_cast<unsigned char>(bytes[i + j])) << (8 * j);
        v.mag.push_back(limb);
    }
    v.trim();
    const Pattern full = Pattern::fromBig(v, size * 8);
    Pattern p = full.resize(k.width, false);
    if (p.resize(size * 8, k.isSigned).compareUnsigned(full) != 0)
        throw KiritoError(who + ": the padding bits of the top byte must be " +
                          (k.isSigned ? "copies of the sign bit" : "0"));
    return p;
}

inline std::string hexText(const Pattern& p) {
    static const char* digits = "0123456789abcdef";
    const uint32_t n = (p.width() + 3) / 4;
    std::string out(n, '0');
    auto w = p.words();
    for (uint32_t d = 0; d < n; ++d) out[n - 1 - d] = digits[(w[d / 16] >> (4 * (d % 16))) & 0xfu];
    return out;
}

inline std::string binText(const Pattern& p) {
    std::string out(p.width(), '0');
    for (uint32_t i = 0; i < p.width(); ++i) if (p.bit(i)) out[p.width() - 1 - i] = '1';
    return out;
}

// 1 to ceil(width/4) hex digits (no prefix, no sign) of a pattern below 2**width.
inline Pattern fromHex(const std::string& s, const Kind& k, const std::string& who) {
    const std::size_t most = (k.width + 3) / 4;
    for (char c : s)
        if (!std::isxdigit(static_cast<unsigned char>(c))) throw KiritoError(who + ": '" + s + "' is not a hex number");
    if (s.empty() || s.size() > most)
        throw KiritoError(who + ": expects 1 to " + std::to_string(most) + " hex digits, got " + std::to_string(s.size()));
    const bigint::Big v = bigint::parseBig(s, 16);
    if (bigint::bitLength(v) > k.width)
        throw KiritoError(who + ": " + s + " does not fit in " + std::to_string(k.width) + " bits");
    return Pattern::fromBig(v, k.width);
}

// T(value): an Integer/BigInt in range or a Bits of the same kind; never a Bool, Float, String or other kind.
inline Handle construct(KiritoVM& vm, const Kind& k, Handle h) {
    if (const BitsVal* b = asBits(vm, h)) {
        if (b->kind == k) return make(vm, k, b->pattern);
        throw KiritoError("bits: " + k.name() + " cannot take a value of type " + b->kind.name() + " directly; use x.cast(" +
                          k.name() + ")");
    }
    if (auto v = exactInteger(vm, h)) return make(vm, k, checkedPattern("bits", *v, k));
    throw KiritoError("bits: " + k.name() + " expects an Integer, a BigInt or a " + k.name() + ", got " +
                      vm.arena().deref(h).typeName());
}

// The shared state layout [width, signed, hexpattern] (serialize, dump, parallel); validated on load.
inline Handle stateList(KiritoVM& vm, const Kind& k, const Pattern* p) {
    RootScope rs(vm);
    Handle list = rs.add(vm.alloc(std::make_unique<ListVal>()));
    auto& l = static_cast<ListVal&>(vm.arena().deref(list));
    l.append(vm.arena(), vm.makeInt(k.width));
    l.append(vm.arena(), vm.makeBool(k.isSigned));
    if (p) l.append(vm.arena(), vm.makeString(hexText(*p)));
    return list;
}
inline Kind stateKind(KiritoVM& vm, Handle state, std::size_t expectedItems, const char* who) {
    const auto* l = dynamic_cast<const ListVal*>(&vm.arena().deref(state));
    if (!l || l->elems.size() != expectedItems) throw KiritoError(std::string(who) + ": invalid state");
    const Object& w = vm.arena().deref(l->elems[0]);
    const Object& s = vm.arena().deref(l->elems[1]);
    if (w.kind() != ValueKind::Integer || s.kind() != ValueKind::Bool) throw KiritoError(std::string(who) + ": invalid state");
    return makeKind(static_cast<const IntVal&>(w).value(), static_cast<const BoolVal&>(s).value(), who);
}

enum class BitOp { And, Or, Xor };

// bitand/bitor/bitxor: two Integers (exact, on the 64-bit two's complement), or a Bits with a Bits of its
// kind or an in-range Integer/BigInt (the result is that kind).
inline Handle bitwise(KiritoVM& vm, BitOp op, Handle a, Handle b, const std::string& who) {
    const BitsVal* ba = asBits(vm, a);
    const BitsVal* bb = asBits(vm, b);
    if (!ba && !bb) {
        const Object& oa = vm.arena().deref(a);
        const Object& ob = vm.arena().deref(b);
        if (oa.kind() != ValueKind::Integer) throw KiritoError(who + ": a must be an Integer or Bits");
        if (ob.kind() != ValueKind::Integer) throw KiritoError(who + ": b must be an Integer or Bits");
        const int64_t x = static_cast<const IntVal&>(oa).value(), y = static_cast<const IntVal&>(ob).value();
        return vm.makeInt(op == BitOp::And ? (x & y) : op == BitOp::Or ? (x | y) : (x ^ y));
    }
    const Kind k = ba ? ba->kind : bb->kind;
    const Pattern pa = operandPattern(vm, a, k, who), pb = operandPattern(vm, b, k, who);
    return make(vm, k, op == BitOp::And ? pa.bitAnd(pb) : op == BitOp::Or ? pa.bitOr(pb) : pa.bitXor(pb));
}

}  // namespace bits

// ----------------------------------------------------------------------------------- out-of-line members

inline bool BitsVal::equals(const ObjectArena&, const Object& other) const {
    if (const auto* b = dynamic_cast<const BitsVal*>(&other)) return bigint::cmp(value(), b->value()) == 0;
    if (other.kind() == ValueKind::Integer)
        return bigint::cmp(value(), bigint::fromInt64(static_cast<const IntVal&>(other).value())) == 0;
    if (const auto* b = dynamic_cast<const BigIntVal*>(&other)) return bigint::cmp(value(), b->val) == 0;
    if (other.kind() == ValueKind::Float) return bigint::equalsFloat(value(), static_cast<const FloatVal&>(other).value());
    return false;   // a Bool is not a number
}

#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

inline Handle BitsVal::binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) {
    using namespace bits;
    switch (op) {
        case BinOp::Eq: return vm.makeBool(equals(vm.arena(), vm.arena().deref(rhs)));
        case BinOp::Ne: return vm.makeBool(!equals(vm.arena(), vm.arena().deref(rhs)));
        case BinOp::Lt: case BinOp::Le: case BinOp::Gt: case BinOp::Ge: {
            int c;
            if (auto v = comparableInteger(vm, rhs)) c = bigint::cmp(value(), *v);
            else if (vm.arena().deref(rhs).kind() == ValueKind::Float)
                c = compareWithFloat(value(), static_cast<const FloatVal&>(vm.arena().deref(rhs)).value());
            else
                throw KiritoError("bits: cannot compare " + kind.name() + " with " + vm.arena().deref(rhs).typeName());
            if (c == 2) return vm.makeBool(false);   // NaN is unordered
            return vm.makeBool(op == BinOp::Lt ? c < 0 : op == BinOp::Le ? c <= 0 : op == BinOp::Gt ? c > 0 : c >= 0);
        }
        case BinOp::Div: throw KiritoError("bits: / is not defined, use //");
        case BinOp::Pow: {
            const Object& e = vm.arena().deref(rhs);
            if (e.kind() != ValueKind::Integer || static_cast<const IntVal&>(e).value() < 0)
                throw KiritoError("bits: the exponent of ** must be a non-negative Integer");
            return make(vm, kind, pattern.pow(static_cast<uint64_t>(static_cast<const IntVal&>(e).value())));
        }
        case BinOp::Add: case BinOp::Sub: case BinOp::Mul: case BinOp::FloorDiv: case BinOp::Mod: break;
        default: return Object::binary(vm, op, self, rhs);
    }
    const Pattern b = operandPattern(vm, rhs, kind, "bits");
    if (op == BinOp::Add) return make(vm, kind, pattern.add(b));
    if (op == BinOp::Sub) return make(vm, kind, pattern.sub(b));
    if (op == BinOp::Mul) return make(vm, kind, pattern.mul(b));
    if (b.isZero()) throw KiritoError("bits: division by zero");
    const auto [q, r] = bigint::divmodFloor(value(), b.toBig(kind.isSigned));
    return make(vm, kind, Pattern::fromBig(op == BinOp::FloorDiv ? q : r, kind.width));
}

inline Handle BitsVal::unary(KiritoVM& vm, UnOp op, Handle self) {
    if (op == UnOp::Neg) return bits::make(vm, kind, pattern.neg());
    return Object::unary(vm, op, self);
}

inline Handle BitsVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    using namespace bits;
    auto selfOf = [](KiritoVM& vm, Handle self) -> const BitsVal& {
        return static_cast<const BitsVal&>(vm.arena().deref(self));
    };
    auto method = [&](const char* fname, std::vector<NativeParam> sig, const char* ret, NativeFn fn) {
        RootScope rs(vm);
        for (const auto& p : sig) if (p.hasDefault) rs.add(p.defaultValue);
        return vm.alloc(std::make_unique<NativeFunction>(fname, std::move(sig), ret, std::move(fn),
                                                         std::vector<Handle>{self}));
    };
    if (name == "type") return makeType(vm, kind);
    if (name == "toint")
        return method("toint", {}, "Integer", [self, selfOf](KiritoVM& vm, std::span<const Handle>) -> Handle {
            const bigint::Big v = selfOf(vm, self).value();
            int64_t small;
            if (!bigint::toInt64(v, small))
                throw KiritoError("toint: " + bigint::toString(v) + " does not fit in an Integer; use tobig()");
            return vm.makeInt(small);
        });
    if (name == "tobig")
        return method("tobig", {}, "BigInt", [self, selfOf](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return bigint::make(vm, selfOf(vm, self).value());
        });
    if (name == "cast")
        return method("cast", {{"t", "BitsType"}}, "Bits", [self, selfOf](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const BitsVal& x = selfOf(vm, self);
            const Kind target = requireType(vm, a[0], "cast");
            return make(vm, target, x.pattern.resize(target.width, x.kind.isSigned));
        });
    if (name == "bit" || name == "withbit") {
        const bool with = name == "withbit";
        std::vector<NativeParam> sig{NativeParam("i", "Integer")};
        if (with) sig.emplace_back("on", "Bool");
        return method(with ? "withbit" : "bit", std::move(sig), with ? "Bits" : "Bool",
                      [self, selfOf, with](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const BitsVal& x = selfOf(vm, self);
            const char* who = with ? "withbit" : "bit";
            const int64_t i = intArg(vm, a[0], who, "i");
            if (i < 0 || i >= static_cast<int64_t>(x.kind.width))
                throw KiritoError(std::string(who) + ": index " + std::to_string(i) + " is out of range for " +
                                  x.kind.name() + " (0 to " + std::to_string(x.kind.width - 1) + ")");
            const auto at = static_cast<uint32_t>(i);
            if (!with) return vm.makeBool(x.pattern.bit(at));
            const Object& on = vm.arena().deref(a[1]);
            if (on.kind() != ValueKind::Bool) throw KiritoError("withbit: on must be a Bool");
            const Pattern mask = Pattern::one(x.kind.width).shl(at);
            return make(vm, x.kind, static_cast<const BoolVal&>(on).value() ? x.pattern.bitOr(mask)
                                                                             : x.pattern.bitAnd(mask.bitNot()));
        });
    }
    if (name == "field")
        return method("field", {{"lo", "Integer"}, {"width", "Integer"}}, "Bits",
                      [self, selfOf](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const BitsVal& x = selfOf(vm, self);
            const int64_t lo = intArg(vm, a[0], "field", "lo"), w = intArg(vm, a[1], "field", "width");
            if (lo < 0 || w < 1 || w > static_cast<int64_t>(x.kind.width) - lo)
                throw KiritoError("field: lo " + std::to_string(lo) + " and width " + std::to_string(w) +
                                  " must satisfy lo >= 0, width >= 1, lo + width <= " + std::to_string(x.kind.width));
            const Kind fk{static_cast<uint32_t>(w), false};
            return make(vm, fk, x.pattern.lshr(static_cast<uint64_t>(lo)).resize(fk.width, false));
        });
    if (name == "tobytes")
        return method("tobytes", {{"order", "String", vm.makeString("little")}}, "Bytes",
                      [self, selfOf](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const BitsVal& x = selfOf(vm, self);
            return vm.alloc(std::make_unique<BytesVal>(toBytes(x.pattern, x.kind, byteOrderIsBig(vm, a[0], "tobytes"))));
        });
    if (name == "hex")
        return method("hex", {}, "String", [self, selfOf](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return vm.makeString(hexText(selfOf(vm, self).pattern));
        });
    if (name == "bin")
        return method("bin", {}, "String", [self, selfOf](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return vm.makeString(binText(selfOf(vm, self).pattern));
        });
    if (name == "_getstate_")
        return method("_getstate_", {}, "List", [self, selfOf](KiritoVM& vm, std::span<const Handle>) -> Handle {
            const BitsVal& x = selfOf(vm, self);
            return stateList(vm, x.kind, &x.pattern);
        });
    if (name == "_setstate_")
        return method("_setstate_", {{"state"}}, "", [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto& x = static_cast<BitsVal&>(vm.arena().deref(self));
            if (x.initialized_) throw KiritoError("Bits _setstate_: cannot re-initialize an established Bits");
            const Kind k = stateKind(vm, a[0], 3, "Bits _setstate_");
            const Object& hex = vm.arena().deref(static_cast<const ListVal&>(vm.arena().deref(a[0])).elems[2]);
            if (hex.kind() != ValueKind::String) throw KiritoError("Bits _setstate_: invalid state");
            x.pattern = fromHex(static_cast<const StrVal&>(hex).value(), k, "Bits _setstate_");
            x.kind = k;
            x.initialized_ = true;
            return vm.none();
        });
    return Object::getAttr(vm, self, name);
}

inline Handle BitsTypeVal::call(KiritoVM& vm, std::span<const Handle> args) {
    if (args.empty()) throw tooFewPositionalError(kind.name(), 1, 0);
    if (args.size() > 1) throwTooManyPositional(kind.name(), 1, args.size());
    return bits::construct(vm, kind, args[0]);
}

inline Handle BitsTypeVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    using namespace bits;
    auto kindOf = [](KiritoVM& vm, Handle self) -> const Kind& {
        return static_cast<const BitsTypeVal&>(vm.arena().deref(self)).kind;
    };
    auto method = [&](const char* fname, std::vector<NativeParam> sig, NativeFn fn) {
        RootScope rs(vm);
        for (const auto& p : sig) if (p.hasDefault) rs.add(p.defaultValue);
        return vm.alloc(std::make_unique<NativeFunction>(fname, std::move(sig), "Bits", std::move(fn),
                                                         std::vector<Handle>{self}));
    };
    if (name == "width") return vm.makeInt(kind.width);
    if (name == "signed") return vm.makeBool(kind.isSigned);
    if (name == "size") return vm.makeInt(byteSize(kind));
    if (name == "name") return vm.makeString(kind.name());
    if (name == "min") return makeNumber(vm, minPattern(kind).toBig(kind.isSigned));
    if (name == "max") return makeNumber(vm, maxPattern(kind).toBig(kind.isSigned));
    const std::string prefix = kind.name() + ".";
    if (name == "wrap")
        return method("wrap", {{"value"}}, [self, kindOf, prefix](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const Kind& k = kindOf(vm, self);
            auto v = exactInteger(vm, a[0]);
            if (!v)
                throw KiritoError(prefix + "wrap: expects an Integer or a BigInt, got " + vm.arena().deref(a[0]).typeName());
            return make(vm, k, Pattern::fromBig(*v, k.width));
        });
    if (name == "frombytes")
        return method("frombytes", {{"b", "Bytes"}, {"order", "String", vm.makeString("little")}},
                      [self, kindOf, prefix](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const Kind& k = kindOf(vm, self);
            const Object& b = vm.arena().deref(a[0]);
            if (!b.isBytesValue()) throw KiritoError(prefix + "frombytes: b must be Bytes");
            const bool big = byteOrderIsBig(vm, a[1], prefix + "frombytes");
            return make(vm, k, fromBytes(static_cast<const BytesVal&>(b).data, k, big, prefix + "frombytes"));
        });
    if (name == "fromhex")
        return method("fromhex", {{"s", "String"}}, [self, kindOf, prefix](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const Kind& k = kindOf(vm, self);
            const Object& s = vm.arena().deref(a[0]);
            if (s.kind() != ValueKind::String) throw KiritoError(prefix + "fromhex: s must be a String");
            return make(vm, k, fromHex(static_cast<const StrVal&>(s).value(), k, prefix + "fromhex"));
        });
    if (name == "_getstate_")
        return vm.alloc(std::make_unique<NativeFunction>("_getstate_", std::vector<NativeParam>{}, "List",
            [self, kindOf](KiritoVM& vm, std::span<const Handle>) -> Handle {
                return stateList(vm, kindOf(vm, self), nullptr);
            }, std::vector<Handle>{self}));
    if (name == "_setstate_")
        return vm.alloc(std::make_unique<NativeFunction>("_setstate_", std::vector<NativeParam>{NativeParam("state")}, "",
            [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                auto& t = static_cast<BitsTypeVal&>(vm.arena().deref(self));
                if (t.initialized_) throw KiritoError("BitsType _setstate_: cannot re-initialize an established BitsType");
                t.kind = stateKind(vm, a[0], 2, "BitsType _setstate_");
                t.initialized_ = true;
                return vm.none();
            }, std::vector<Handle>{self}));
    return Object::getAttr(vm, self, name);
}

// ------------------------------------------------------------------------------------- the `bits` module
class BitsModule : public NativeModule {
public:
    std::string name() const override { return "bits"; }

    void setup(ModuleBuilder& m) override {
        using namespace bits;
        KiritoVM& vm = m.vm();

        vm.registerDeserializer("bits.Bits", [](KiritoVM& v, Handle) -> Handle {
            return v.alloc(std::make_unique<BitsVal>());
        });
        vm.registerDeserializer("bits.BitsType", [](KiritoVM& v, Handle) -> Handle {
            return v.alloc(std::make_unique<BitsTypeVal>());
        });

        m.fn("Bits", {{"width", "Integer"}, {"signed", "Bool", vm.makeBool(false)}}, "BitsType",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const int64_t width = intArg(vm, a[0], "Bits", "width");
            const Object& s = vm.arena().deref(a[1]);
            if (s.kind() != ValueKind::Bool) throw KiritoError("Bits: signed must be a Bool");
            return makeType(vm, makeKind(width, static_cast<const BoolVal&>(s).value(), "Bits"));
        });
        for (uint32_t w : {8u, 16u, 32u, 64u, 128u}) {
            m.value("u" + std::to_string(w), makeType(vm, Kind{w, false}));
            m.value("i" + std::to_string(w), makeType(vm, Kind{w, true}));
        }

        m.fn("bitand", {{"a", "[Integer, Bits]"}, {"b", "[Integer, Bits]"}}, "[Integer, Bits]", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return bitwise(vm, BitOp::And, a[0], a[1], "bitand");
        });
        m.fn("bitor", {{"a", "[Integer, Bits]"}, {"b", "[Integer, Bits]"}}, "[Integer, Bits]", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return bitwise(vm, BitOp::Or, a[0], a[1], "bitor");
        });
        m.fn("bitxor", {{"a", "[Integer, Bits]"}, {"b", "[Integer, Bits]"}}, "[Integer, Bits]", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return bitwise(vm, BitOp::Xor, a[0], a[1], "bitxor");
        });
        m.fn("bitnot", {{"a", "[Integer, Bits]"}}, "[Integer, Bits]", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (const BitsVal* b = asBits(vm, a[0])) return make(vm, b->kind, b->pattern.bitNot());
            return vm.makeInt(~intArgOrBits(vm, a[0], "bitnot", "a"));   // ~a == -a - 1, exact
        });
        m.fn("shl", {{"a", "[Integer, Bits]"}, {"n", "Integer"}}, "[Integer, Bits]", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (const BitsVal* b = asBits(vm, a[0])) return make(vm, b->kind, b->pattern.shl(shiftCount(vm, a[1], "shl")));
            const int64_t x = intArgOrBits(vm, a[0], "shl", "a");
            return vm.makeInt(checkedShl(x, static_cast<int64_t>(shiftCount(vm, a[1], "shl"))));
        });
        m.fn("shr", {{"a", "[Integer, Bits]"}, {"n", "Integer"}}, "[Integer, Bits]", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (const BitsVal* b = asBits(vm, a[0])) {
                const uint64_t n = shiftCount(vm, a[1], "shr");
                return make(vm, b->kind, b->kind.isSigned ? b->pattern.ashr(n) : b->pattern.lshr(n));
            }
            const int64_t x = intArgOrBits(vm, a[0], "shr", "a");
            const uint64_t n = shiftCount(vm, a[1], "shr");
            return vm.makeInt(n >= 64 ? (x < 0 ? -1 : 0) : x >> n);   // arithmetic: C++20 defines >> on negatives
        });
        m.fn("rotl", {{"x", "Bits"}, {"n", "Integer"}}, "Bits", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const BitsVal& x = requireBits(vm, a[0], "rotl", "x");
            return make(vm, x.kind, x.pattern.rotl(shiftCount(vm, a[1], "rotl")));
        });
        m.fn("rotr", {{"x", "Bits"}, {"n", "Integer"}}, "Bits", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const BitsVal& x = requireBits(vm, a[0], "rotr", "x");
            return make(vm, x.kind, x.pattern.rotr(shiftCount(vm, a[1], "rotr")));
        });
        m.fn("popcount", {{"x", "Bits"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return vm.makeInt(requireBits(vm, a[0], "popcount", "x").pattern.popcount());
        });
        m.fn("clz", {{"x", "Bits"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return vm.makeInt(requireBits(vm, a[0], "clz", "x").pattern.clz());
        });
        m.fn("ctz", {{"x", "Bits"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return vm.makeInt(requireBits(vm, a[0], "ctz", "x").pattern.ctz());
        });
    }

private:
    // The Integer operand of a bit function whose first operand is not a Bits.
    static int64_t intArgOrBits(KiritoVM& vm, Handle h, const char* who, const char* param) {
        const Object& o = vm.arena().deref(h);
        if (o.kind() != ValueKind::Integer) throw KiritoError(std::string(who) + ": " + param + " must be an Integer or Bits");
        return static_cast<const IntVal&>(o).value();
    }
};

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif

}  // namespace kirito

#endif
