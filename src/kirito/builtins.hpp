#ifndef KIRITO_BUILTINS_HPP
#define KIRITO_BUILTINS_HPP
#include <span>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "arena.hpp"
#include "object.hpp"

namespace kirito {

// Byte offset of each UTF-8 code point in s (so strings index/slice by character, not byte).
inline std::vector<std::size_t> utf8Starts(const std::string& s) {
    std::vector<std::size_t> starts;
    for (std::size_t i = 0; i < s.size(); i += utf8Width(static_cast<unsigned char>(s[i]))) starts.push_back(i);
    return starts;
}
inline std::size_t utf8Length(const std::string& s) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < s.size(); i += utf8Width(static_cast<unsigned char>(s[i]))) ++n;
    return n;
}

// Decode the single code point starting at byte `i` (caller guarantees a valid start). Returns the
// code point; advances nothing (the byte width is recoverable from the lead byte).
inline unsigned utf8DecodeAt(const std::string& s, std::size_t i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) return c;
    if ((c >> 5) == 0x6 && i + 1 < s.size())
        return ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
    if ((c >> 4) == 0xE && i + 2 < s.size())
        return ((c & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
               (static_cast<unsigned char>(s[i + 2]) & 0x3F);
    if ((c >> 3) == 0x1E && i + 3 < s.size())
        return ((c & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
               ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
               (static_cast<unsigned char>(s[i + 3]) & 0x3F);
    return c;
}

// Unicode case mapping for the ranges that matter for European text: ASCII (U+0041..), Latin-1
// Supplement (U+00C0..U+00FF), and Latin Extended-A (U+0100..U+017F, which covers all Polish
// letters ąćęłńóśźż and friends). Outside these ranges the code point is returned unchanged. Full
// Unicode case folding (Greek, Cyrillic, special cases) is a future enrichment.
inline unsigned utf8ToUpperCp(unsigned cp) {
    if (cp >= 'a' && cp <= 'z') return cp - 32;
    if (cp >= 0x00E0 && cp <= 0x00FE && cp != 0x00F7) return cp - 32;  // à..þ (skip ÷)
    if (cp == 0x00FF) return 0x0178;                                   // ÿ -> Ÿ
    if (cp >= 0x0100 && cp <= 0x017F) {
        if (cp == 0x0131) return 'I';                                  // ı -> I
        if (cp == 0x017F) return 'S';                                  // ſ -> S
        if (cp >= 0x0139 && cp <= 0x0148) return (cp % 2 == 0) ? cp - 1 : cp;  // Ĺ..ň: odd=upper
        // U+0100..U+0137 and U+014A..U+0177 alternate upper(even)/lower(odd).
        if ((cp <= 0x0137) || (cp >= 0x014A && cp <= 0x0177)) return (cp % 2 == 1) ? cp - 1 : cp;
        if (cp >= 0x0179 && cp <= 0x017E) return (cp % 2 == 0) ? cp - 1 : cp;  // Ź..ž: even=upper
    }
    return cp;
}
inline unsigned utf8ToLowerCp(unsigned cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    if (cp >= 0x00C0 && cp <= 0x00DE && cp != 0x00D7) return cp + 32;  // À..Þ (skip ×)
    if (cp == 0x0178) return 0x00FF;                                   // Ÿ -> ÿ
    if (cp == 0x0130) return 'i';                                      // İ -> i
    if (cp >= 0x0100 && cp <= 0x017F) {
        if (cp >= 0x0139 && cp <= 0x0148) return (cp % 2 == 1) ? cp + 1 : cp;  // Ĺ..ň
        if ((cp <= 0x0137) || (cp >= 0x014A && cp <= 0x0177)) return (cp % 2 == 0) ? cp + 1 : cp;
        if (cp >= 0x0179 && cp <= 0x017E) return (cp % 2 == 1) ? cp + 1 : cp;  // Ź..ž
    }
    return cp;
}

// Append code point `cp` to `out` as UTF-8. A value above U+10FFFF or a UTF-16 surrogate has no UTF-8 form, and
// writing its bit pattern anyway would make an invalid String, so it throws. The interpreter's callers hand in a
// checked value (chr, JSON's \u escapes, a byte) or one decoded from a String, which is a scalar value unless the
// String was made from unchecked bytes; the check guards those and the C++ API.
inline void utf8Encode(unsigned cp, std::string& out) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        char hex[16];
        std::snprintf(hex, sizeof hex, "%04X", cp);
        throw KiritoError(std::string("utf8Encode: U+") + hex +
                          " is not a Unicode scalar value (above U+10FFFF or a surrogate)");
    }
    if (cp < 0x80) out += static_cast<char>(cp);
    else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// Render a double: shortest sensible form, always with a decimal point
// (so 2.0 prints "2.0", not "2"), while non-finite values pass through.
inline std::string floatToString(double d) {
    if (std::isnan(d)) return "nan";  // a NaN's sign bit is meaningless, but glibc %.15g leaks a set
                                      // one as "-nan" (e.g. inf - inf) — canonicalise every NaN to "nan".
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.15g", d);
    // Round-trip-overflow guard: %.15g rounds DBL_MAX *up* to 1.79769313486232e+308, which re-parses
    // to +inf (and even fails String->Float). For a finite value whose 15-digit form overflows, fall
    // back to the exact 17-digit form (always round-trips, never overflows). Normal values keep %.15g.
    if (std::isfinite(d) && !std::isfinite(std::strtod(buf, nullptr)))
        std::snprintf(buf, sizeof(buf), "%.17g", d);
    std::string s(buf);
    if (s.find_first_of(".eEni") == std::string::npos) s += ".0";
    return s;
}

// Render a double in its SHORTEST form that still round-trips exactly (parse(repr(d)) == d).
// Used where a float must survive a serialize/parse cycle (json) — unlike the
// display floatToString, which favours a clean %.15g and so isn't always round-trippable. Clean for
// ordinary values (0.1 -> "0.1") yet exact for awkward ones (0.1+0.2 -> "0.30000000000000004").
// The digits are std::to_chars's: the fewest that round-trip, and of those the nearest. They are not
// reprinted with %.*g: rounding the exact value to that many digits can land on a tie, which %g breaks to
// even, away from the double (2**-24 is 5.9604644775390625e-08, and 5.960464477539062e-08 is another double).
// Only the layout is %g's, with a precision of at least 15 so that it keeps "100000.0", not "1e+05"; a
// subnormal has fewer digits than that, so it uses its own count.
inline std::string floatToRoundtrip(double d) {
    if (!std::isfinite(d)) return floatToString(d);
    char sci[32];
    const auto res = std::to_chars(sci, sci + sizeof(sci), d, std::chars_format::scientific);
    const std::string_view text(sci, static_cast<std::size_t>(res.ptr - sci));
    const std::size_t e = text.find('e');
    std::string digits;
    for (char c : text.substr(0, e)) if (c >= '0' && c <= '9') digits += c;
    const int exponent = std::stoi(std::string(text.substr(e + 1)));
    const bool subnormal = std::fpclassify(d) == FP_SUBNORMAL;
    const int precision = subnormal ? static_cast<int>(digits.size()) : std::max(static_cast<int>(digits.size()), 15);
    std::string s = std::signbit(d) ? "-" : "";
    if (exponent < -4 || exponent >= precision) {
        s += digits.substr(0, 1);
        if (digits.size() > 1) s += "." + digits.substr(1);
        const int magnitude = exponent < 0 ? -exponent : exponent;
        s += exponent < 0 ? "e-" : "e+";
        if (magnitude < 10) s += "0";
        s += std::to_string(magnitude);
    } else if (exponent < 0) {
        s += "0." + std::string(static_cast<std::size_t>(-exponent - 1), '0') + digits;
    } else {
        const auto whole = static_cast<std::size_t>(exponent) + 1;
        if (digits.size() <= whole) s += digits + std::string(whole - digits.size(), '0') + ".0";
        else s += digits.substr(0, whole) + "." + digits.substr(whole);
    }
    return s;
}

// 2^63, exact in double (-kTwo63 == INT64_MIN). The one authoritative int64 boundary: casting a
// double outside [-2^63, 2^63) to int64 is UB, and Integer↔Float ==/<,>/hashing must all agree on
// the SAME cut. Every float→int guard (Integer()/round()/floor/ceil, FloatVal::hash, compareIntFloat,
// BigInt↔Float compare, datetime) shares this constant + predicate so the boundary can never drift.
inline constexpr double kTwo63 = 9223372036854775808.0;
inline bool doubleFitsInt64(double d) { return d >= -kTwo63 && d < kTwo63; }

// The magnitude of a finite, integral double as little-endian base-2^32 limbs without a trailing zero limb.
// Exact: such a double is a 53-bit mantissa times a power of two.
inline std::vector<uint32_t> integralDoubleMagnitude(double d) {
    int exponent = 0;
    const double fraction = std::frexp(std::fabs(d), &exponent);   // |d| = fraction * 2^exponent
    uint64_t mantissa = static_cast<uint64_t>(std::ldexp(fraction, 53));
    int shift = exponent - 53;
    if (shift < 0) {   // the bits shifted out are zero, because d is integral
        mantissa >>= -shift;
        shift = 0;
    }
    std::vector<uint32_t> limbs(static_cast<std::size_t>(shift / 32), 0);
    const int bitShift = shift % 32;
    const uint64_t low = mantissa << bitShift;
    const uint64_t high = bitShift == 0 ? 0 : mantissa >> (64 - bitShift);
    limbs.push_back(static_cast<uint32_t>(low));
    limbs.push_back(static_cast<uint32_t>(low >> 32));
    limbs.push_back(static_cast<uint32_t>(high));
    while (!limbs.empty() && limbs.back() == 0) limbs.pop_back();
    return limbs;
}

// Exact three-way comparison of an int64 and a double, WITHOUT the lossy (double)int round-trip that
// collapses |int| > 2^53 (e.g. 2^53+1 and the float 2^53 are distinct, and INT64_MAX != 2.0^63).
// Returns -1 (i < f), 0 (i == f), +1 (i > f), or 2 (UNORDERED — f is NaN). This is what keeps
// Integer↔Float ==/!=/<,<=,>,>= EXACT, so equality agrees with ordering and with hashing.
inline int compareIntFloat(int64_t i, double f) {
    if (f != f) return 2;                                 // NaN is unordered with everything
    if (f >= kTwo63) return -1;                            // f >= 2^63 > every int64  -> i < f (shared boundary, builtins.hpp)
    if (f < -kTwo63) return +1;                            // f < -2^63 < every int64  -> i > f
    double ff = std::floor(f);                             // f now in [-2^63, 2^63): floor(f) fits int64
    int64_t fi = static_cast<int64_t>(ff);                // exact (ff integral and in range)
    if (i < fi) return -1;
    if (i > fi) return +1;
    return f > ff ? -1 : 0;                                // i == floor(f); a fractional part means i < f
}
inline bool intFloatEqual(int64_t i, double f) { return compareIntFloat(i, f) == 0; }

// x ** y for Float operands: the single rule behind `**`, `math.pow` and tensor `**`. Two finite cases have no
// real result and throw; everything else is IEEE pow, so a NaN passes through and an infinite operand gives the
// IEEE value ((-inf) ** 0.5 is inf, 0 ** -inf is inf, inf ** -1 is 0).
inline double realPow(double x, double y) {
    if (std::isfinite(x) && std::isfinite(y)) {
        if (x == 0.0 && y < 0.0) throw KiritoError("zero cannot be raised to a negative power");
        if (x < 0.0 && y != std::floor(y)) throw KiritoError("a negative base cannot be raised to a fractional power");
    }
    return std::pow(x, y);
}

// Floor-modulo of doubles: fmod is exact but truncates toward zero, so correct it to take the divisor's
// sign, also for a zero remainder. Forming it as x - floor(x/y)*y would lose the remainder for a large |x/y|.
inline double floorModD(double x, double y) {
    const double r = std::fmod(x, y);
    if (r == 0.0) return std::copysign(0.0, y);
    return (r < 0.0) != (y < 0.0) ? r + y : r;
}
// Floor-division that agrees with floorModD: floorDivD(x, y) * y + floorModD(x, y) is x. floor(x / y) does
// not, because x / y may already have been rounded up to a whole number (1.0 / 0.1 is 10.0, the floor is 9).
inline double floorDivD(double x, double y) {
    const double r = std::fmod(x, y);
    double quotient = (x - r) / y;                                    // whole, up to a rounding error
    if (r != 0.0 && (r < 0.0) != (y < 0.0)) quotient -= 1.0;
    if (quotient == 0.0) return std::copysign(0.0, x / y);
    const double whole = std::floor(quotient);
    return quotient - whole > 0.5 ? whole + 1.0 : whole;
}

// Convert a whole double to int64 safely: casting a NaN/inf/out-of-range double to int64 is UB, so guard. `who` names
// the operation and the message the value, as it prints: "floor: result 1e+20 is out of Integer range".
inline int64_t toInt64Checked(double d, const char* who) {
    if (std::isnan(d)) throw KiritoError(std::string(who) + ": cannot convert NaN to Integer");
    if (std::isinf(d)) throw KiritoError(std::string(who) + ": cannot convert infinity to Integer");
    if (!doubleFitsInt64(d))
        throw KiritoError(std::string(who) + ": result " + floatToString(d) + " is out of Integer range");
    return static_cast<int64_t>(d);
}

// n and k of comb/perm, for math's Integers and int's BigInts alike: the one check, and wording, of both modules.
// Each count must be non-negative, n checked first; `show` renders a count for the message.
template <class Count, class IsNegative, class Show>
void checkCombPermCounts(const char* who, const Count& n, const Count& k, IsNegative isNegative, Show show) {
    if (isNegative(n)) throw KiritoError(std::string(who) + ": n must be non-negative, got " + show(n));
    if (isNegative(k)) throw KiritoError(std::string(who) + ": k must be non-negative, got " + show(k));
}

// The unit value. Interned once per VM, so every `None` shares one arena slot.
class NoneVal : public Object {
public:
    ValueKind kind() const override { return ValueKind::None; }
    std::string typeName() const override { return "None"; }
    bool truthy() const override { return false; }
    std::string str(StringifyCtx&) const override { return "None"; }
    bool equals(const ObjectArena&, const Object& other) const override {
        return other.kind() == ValueKind::None;
    }
    bool hashable() const override { return true; }
    HashValue hash() const override { return 0; }
};

// The Ellipsis singleton (`...`) — a basic-indexing placeholder that expands to as many full slices as
// fill a container's remaining axes. Interned once per VM, like None.
class EllipsisVal : public Object {
public:
    ValueKind kind() const override { return ValueKind::Ellipsis; }
    std::string typeName() const override { return "Ellipsis"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "..."; }
    bool equals(const ObjectArena&, const Object& other) const override { return other.kind() == ValueKind::Ellipsis; }
    bool hashable() const override { return true; }
    HashValue hash() const override { return 0x2e2e2eu; }
};

// A slice (start:stop:step) as a first-class value. Each bound is a Handle that may be None (omitted —
// resolved against a length at use, via the shared slice resolver). Produced by the `a:b:c` subscript
// literal and by the `slice()` builtin; consumed by getItem/setItem (Tensor axes, a user `_getitem_`).
// Immutable. Holds three Handles, so children() enumerates them for the GC.
class SliceVal : public Object {
public:
    SliceVal(Handle start, Handle stop, Handle step) : start_(start), stop_(stop), step_(step) {}
    ValueKind kind() const override { return ValueKind::Slice; }
    std::string typeName() const override { return "Slice"; }
    bool truthy() const override { return true; }
    bool equals(const ObjectArena& a, const Object& other) const override {
        if (other.kind() != ValueKind::Slice) return false;
        const auto& o = static_cast<const SliceVal&>(other);
        EqualsGuard guard;   // a bound may be a Slice in turn
        return a.deref(start_).equals(a, a.deref(o.start_)) &&
               a.deref(stop_).equals(a, a.deref(o.stop_)) &&
               a.deref(step_).equals(a, a.deref(o.step_));
    }
    std::string str(StringifyCtx& ctx) const override;                       // "slice(a, b, c)" (runtime.hpp)
    Handle getAttr(KiritoVM&, Handle self, std::string_view name) override;  // .start/.stop/.step/.indices()
    std::vector<std::string> inspectMembers() const override {
        return {"start", "stop", "step", "indices(length) -> List"};
    }
    void children(std::vector<Handle>& out) const override {
        if (start_.slot) out.push_back(start_);
        if (stop_.slot) out.push_back(stop_);
        if (step_.slot) out.push_back(step_);
    }
    Handle startH() const { return start_; }
    Handle stopH() const { return stop_; }
    Handle stepH() const { return step_; }

private:
    Handle start_, stop_, step_;
};

// Boolean. Interned per VM (True/False each share one slot).
class BoolVal : public Object {
public:
    explicit BoolVal(bool v) : value_(v) {}
    bool value() const { return value_; }

    ValueKind kind() const override { return ValueKind::Bool; }
    std::string typeName() const override { return "Bool"; }
    bool truthy() const override { return value_; }
    std::string str(StringifyCtx&) const override { return value_ ? "True" : "False"; }
    bool equals(const ObjectArena&, const Object& other) const override {
        return other.kind() == ValueKind::Bool &&
               static_cast<const BoolVal&>(other).value_ == value_;
    }
    bool hashable() const override { return true; }
    // Bool is its own type and — Kirito is strongly typed — never compares equal to an Integer
    // (`True == 1` is False; `{True: _, 1: _}` keeps two distinct keys). So the only hash constraint is
    // AMONG Bools (equal Bools share a hash), which the two-valued `value_` satisfies trivially. Hashing
    // to 0/1 via the same integer hash the Integer/BigInt families use is just a simple, stable
    // choice: True and Integer 1 may land in the same bucket, but equals() keeps them separate keys.
    HashValue hash() const override { return hashmix::hashInt(value_ ? 1 : 0); }

private:
    bool value_;
};

namespace detail {
// Marks bytes the interpreter itself knows to be UTF-8 (they were built from Strings, or checked already), so a
// String made of them skips the check. Internal: an embedder's bytes always go through the check.
struct KnownUtf8 {};
}  // namespace detail

// Immutable text: well-formed UTF-8, always (indexing, len and the case mappings rely on it). Hash is computed
// once and cached.
class StrVal : public Object {
public:
    explicit StrVal(std::string v) : StrVal(detail::KnownUtf8{}, std::move(v)) {
        if (!ascii_) requireUtf8(value_, "the bytes of a new String", 0);
    }
    StrVal(detail::KnownUtf8, std::string v) : value_(std::move(v)), hash_(hashmix::hashBytes(value_.data(), value_.size())) {
        ascii_ = true;
        for (unsigned char c : value_) if (c >= 0x80) { ascii_ = false; break; }
    }
    const std::string& value() const { return value_; }
    std::size_t nativeBytes() const override { return value_.size(); }

    // A pure-ASCII string maps code-point index == byte index, so indexing/slicing/length are O(1)
    // with no scan. Computed once at construction (the value is immutable).
    bool isAscii() const { return ascii_; }
    // The byte offset of each code point. For non-ASCII strings this is built once and cached, so
    // repeated indexing (e.g. a lexer scanning char by char) is not O(n) per access. ASCII strings
    // never need it (use the byte index directly).
    const std::vector<std::size_t>& codePointStarts() const {
        if (!starts_.has_value()) starts_ = utf8Starts(value_);
        return *starts_;
    }

    ValueKind kind() const override { return ValueKind::String; }
    std::string typeName() const override { return "String"; }
    bool truthy() const override { return !value_.empty(); }
    std::string str(StringifyCtx&) const override { return value_; }
    bool equals(const ObjectArena&, const Object& other) const override {
        return other.kind() == ValueKind::String &&
               static_cast<const StrVal&>(other).value_ == value_;
    }
    bool hashable() const override { return true; }
    HashValue hash() const override { return hash_; }
    // A String's hash() is a fixed, public function an attacker can precompute collisions for, so bucket
    // placement keys the VM's random seed in at the byte level (SipHash) — see hashmix.hpp / Object.
    std::size_t bucketHash(std::uint64_t seed) const override {
        // Dict/Set lookups call this on every access; the string is immutable and a VM's seed is fixed
        // for its lifetime, so cache the SipHash and only recompute if the seed ever differs. The cache
        // is a derived, per-object field (never serialized); objects are VM/thread-confined, so no race.
        if (!bucketHashSeed_.has_value() || *bucketHashSeed_ != seed) {
            bucketHash_ = hashmix::seededBytes(seed, value_.data(), value_.size());
            bucketHashSeed_ = seed;
        }
        return bucketHash_;
    }
    std::optional<int64_t> length(KiritoVM&) override {
        return static_cast<int64_t>(ascii_ ? value_.size() : codePointStarts().size());
    }

    Handle binary(KiritoVM&, BinOp, Handle self, Handle rhs) override;
    Handle getItem(KiritoVM&, std::span<const Handle> keys) override;
    Handle slice(KiritoVM&, Handle start, Handle stop, Handle step) override;
    std::optional<std::vector<Handle>> iterate(KiritoVM&) override;
    bool contains(KiritoVM&, Handle value) override;
    Handle getAttr(KiritoVM&, Handle self, std::string_view name) override;
    std::vector<std::string> inspectMembers() const override;  // String's methods (runtime.hpp)

private:
    std::string value_;
    HashValue hash_;
    bool ascii_;
    mutable std::optional<std::vector<std::size_t>> starts_;  // lazily built code-point offsets (non-ASCII)
    mutable std::size_t bucketHash_ = 0;                      // cached seeded SipHash (see bucketHash)
    mutable std::optional<std::uint64_t> bucketHashSeed_;     // the seed bucketHash_ was computed for
};

// 64-bit signed integer.
class IntVal : public Object {
public:
    explicit IntVal(int64_t v) : value_(v) {}
    int64_t value() const { return value_; }

    ValueKind kind() const override { return ValueKind::Integer; }
    std::string typeName() const override { return "Integer"; }
    bool truthy() const override { return value_ != 0; }
    std::string str(StringifyCtx&) const override { return std::to_string(value_); }
    bool equals(const ObjectArena&, const Object& other) const override;
    bool hashable() const override { return true; }
    HashValue hash() const override { return hashmix::hashInt(value_); }

    Handle binary(KiritoVM&, BinOp, Handle self, Handle rhs) override;
    Handle unary(KiritoVM&, UnOp, Handle self) override;
    Handle getAttr(KiritoVM&, Handle self, std::string_view name) override;  // .compare() (runtime.hpp)
    std::vector<std::string> inspectMembers() const override;

private:
    int64_t value_;
};

// Double-precision floating point. Equality is EXACT IEEE-754 (see floatEqual in runtime.hpp); use
// the .compare(other, reltol=, abstol=) method for approximate comparison.
class FloatVal : public Object {
public:
    explicit FloatVal(double v) : value_(v) {}
    double value() const { return value_; }

    ValueKind kind() const override { return ValueKind::Float; }
    std::string typeName() const override { return "Float"; }
    bool truthy() const override { return value_ != 0.0; }
    std::string str(StringifyCtx&) const override { return floatToString(value_); }
    bool equals(const ObjectArena&, const Object& other) const override;
    bool hashable() const override { return true; }
    HashValue hash() const override;

    Handle binary(KiritoVM&, BinOp, Handle self, Handle rhs) override;
    Handle unary(KiritoVM&, UnOp, Handle self) override;
    Handle getAttr(KiritoVM&, Handle self, std::string_view name) override;  // .compare() (runtime.hpp)
    std::vector<std::string> inspectMembers() const override;

private:
    double value_;
};

// repr of a String: quoted and escaped, so it reads back unambiguously when shown inside
// a container ([""] vs [] must differ; ["a", "b"] not [a, b]). Prefers single quotes, switching to
// double only when the text has a single quote but no double.
inline std::string reprString(const std::string& s) {
    char quote = '\'';
    if (s.find('\'') != std::string::npos && s.find('"') == std::string::npos) quote = '"';
    std::string out;
    out += quote;
    for (char c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (c == quote || c == '\\') { out += '\\'; out += c; }
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else if (c == '\r') out += "\\r";
        else if (uc < 0x20 || uc == 0x7f) { char b[8]; std::snprintf(b, sizeof(b), "\\x%02x", uc); out += b; }  // 0x7f = DEL: a lone control byte that a terminal would eat, breaking the read-back-unambiguously contract
        else out += c;
    }
    out += quote;
    return out;
}

// Stringify a value as it should appear as an *element* of a container: a String is repr'd (quoted),
// everything else uses its normal str() — and nested containers recurse through this same helper for
// their own elements, so quoting is consistent at every depth. This is the str()-vs-repr distinction:
// a bare `print(s)` shows the raw text, but `print([s])` shows the quoted form.
// Defined in runtime.hpp, where KiritoVM is complete.
inline std::string stringifyChild(StringifyCtx& ctx, Handle h);

}  // namespace kirito

#endif
