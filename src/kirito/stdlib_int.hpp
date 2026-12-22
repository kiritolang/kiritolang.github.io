#ifndef KIRITO_STDLIB_INT_HPP
#define KIRITO_STDLIB_INT_HPP

// The `int` module: arbitrary-precision integers (a `BigInt` value type) plus the integer-meaningful
// math functions (gcd/lcm/factorial/comb/perm/isqrt/abs/pow/modpow/modinv) and primality
// (deterministic trial-division `isprime`, deterministic polynomial-time `isprimeaks` (AKS), and
// probabilistic Miller-Rabin `isprobableprime`) — the exact/unbounded analogues of the
// int64 `math` builtins, carried in their own module the way `complex` carries its analytic set.
//
// BigInt is pure C++ (no GMP): a sign + a little-endian base-2^32 magnitude, with schoolbook add/sub/
// mul, long division (floor semantics matching native Integer //, %), fast exponentiation, and modpow.
// It follows Kirito's reflected-operator rule — arithmetic dispatches on the LEFT operand only, so
// `BigInt(2)+3` works while `3+BigInt(2)` throws; only `==`/`!=` are symmetric — and its true division
// `/` yields a Float (the language-wide "/ is true division" rule), lossy beyond double range exactly
// as Integer/Integer already is.

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "builtins.hpp"
#include "collections.hpp"
#include "native.hpp"
#include "rand_compat.hpp"
#include "wide_int.hpp"

namespace kirito {

namespace bigint {

// 2^20 limbs of 32 bits => ~10M decimal digits: a memory guard so a runaway mul/pow/factorial/parse throws
// instead of OOMing (mirrors kMaxRepeat's role for strings/lists).
constexpr std::size_t kMaxLimbs = std::size_t(1) << 20;
inline void checkSize(std::size_t limbs) {
    if (limbs > kMaxLimbs) throw KiritoError("int: number too large (exceeds size limit)");
}

// A signed big integer: little-endian base-2^32 magnitude with no trailing zero limbs; canonical zero
// is an empty magnitude with neg == false.
struct Big {
    bool neg = false;
    std::vector<uint32_t> mag;
    bool isZero() const { return mag.empty(); }
    void trim() {
        while (!mag.empty() && mag.back() == 0) mag.pop_back();
        if (mag.empty()) neg = false;
    }
};

// ---- unsigned magnitude primitives ----
inline int cmpMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    for (std::size_t i = a.size(); i-- > 0;)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}
inline std::vector<uint32_t> addMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    std::vector<uint32_t> r;
    std::size_t n = a.size() > b.size() ? a.size() : b.size();
    r.reserve(n + 1);
    uint64_t carry = 0;
    for (std::size_t i = 0; i < n; ++i) {
        uint64_t s = carry;
        if (i < a.size()) s += a[i];
        if (i < b.size()) s += b[i];
        r.push_back(static_cast<uint32_t>(s));
        carry = s >> 32;
    }
    if (carry) r.push_back(static_cast<uint32_t>(carry));
    return r;
}
// a - b, requires a >= b (magnitudes).
inline std::vector<uint32_t> subMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    std::vector<uint32_t> r;
    r.reserve(a.size());
    int64_t borrow = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        int64_t s = static_cast<int64_t>(a[i]) - borrow - (i < b.size() ? static_cast<int64_t>(b[i]) : 0);
        if (s < 0) { s += (int64_t(1) << 32); borrow = 1; } else borrow = 0;
        r.push_back(static_cast<uint32_t>(s));
    }
    while (!r.empty() && r.back() == 0) r.pop_back();
    return r;
}
inline std::vector<uint32_t> mulMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    if (a.empty() || b.empty()) return {};
    checkSize(a.size() + b.size());
    std::vector<uint32_t> r(a.size() + b.size(), 0);
    for (std::size_t i = 0; i < a.size(); ++i) {
        uint64_t carry = 0;
        for (std::size_t j = 0; j < b.size(); ++j) {
            uint64_t cur = static_cast<uint64_t>(r[i + j]) + static_cast<uint64_t>(a[i]) * b[j] + carry;
            r[i + j] = static_cast<uint32_t>(cur);
            carry = cur >> 32;
        }
        std::size_t k = i + b.size();
        while (carry) {
            uint64_t cur = static_cast<uint64_t>(r[k]) + carry;
            r[k] = static_cast<uint32_t>(cur);
            carry = cur >> 32;
            ++k;
        }
    }
    while (!r.empty() && r.back() == 0) r.pop_back();
    return r;
}
inline std::vector<uint32_t> shiftRight1(std::vector<uint32_t> v) {
    uint32_t carry = 0;
    for (std::size_t i = v.size(); i-- > 0;) {
        uint32_t nc = v[i] & 1u;
        v[i] = static_cast<uint32_t>((v[i] >> 1) | (carry << 31));
        carry = nc;
    }
    while (!v.empty() && v.back() == 0) v.pop_back();
    return v;
}
// a = a / d in place (trimmed); returns the remainder. d != 0.
inline uint32_t divSmallInPlace(std::vector<uint32_t>& a, uint32_t d) {
    uint64_t rem = 0;
    for (std::size_t i = a.size(); i-- > 0;) {
        const uint64_t cur = (rem << 32) | a[i];
        a[i] = static_cast<uint32_t>(cur / d);
        rem = cur % d;
    }
    while (!a.empty() && a.back() == 0) a.pop_back();
    return static_cast<uint32_t>(rem);
}
// Magnitude divmod, b != 0 and trimmed. Returns {quotient, remainder}, both trimmed. Knuth's Algorithm D
// (TAOCP 4.3.1) on 32-bit limbs: O(size(a) * size(b)) limb operations, one quotient limb per step (a
// bit-at-a-time division costs about 32 times as much, which made modpow, and so isprobableprime, slow).
inline std::pair<std::vector<uint32_t>, std::vector<uint32_t>>
divmodMag(const std::vector<uint32_t>& a, const std::vector<uint32_t>& b) {
    if (cmpMag(a, b) < 0) return {{}, a};
    if (b.size() == 1) {
        std::vector<uint32_t> q = a;
        const uint32_t r = divSmallInPlace(q, b[0]);
        return {std::move(q), r != 0 ? std::vector<uint32_t>{r} : std::vector<uint32_t>{}};
    }
    constexpr uint64_t kBase = uint64_t(1) << 32;
    const std::size_t n = b.size(), m = a.size() - n;
    // Normalize: shift both so the divisor's top limb has its high bit set, which bounds each estimated
    // quotient limb to at most 2 too large.
    const unsigned s = static_cast<unsigned>(std::countl_zero(b.back()));
    auto shifted = [s](const std::vector<uint32_t>& x, std::size_t size) {
        std::vector<uint32_t> out(size, 0);
        for (std::size_t i = 0; i < x.size(); ++i) {
            out[i] |= s == 0 ? x[i] : x[i] << s;
            if (s != 0 && i + 1 < size) out[i + 1] = x[i] >> (32 - s);
        }
        return out;
    };
    const std::vector<uint32_t> v = shifted(b, n);
    std::vector<uint32_t> u = shifted(a, a.size() + 1);
    std::vector<uint32_t> q(m + 1, 0);
    for (std::size_t j = m + 1; j-- > 0;) {
        const uint64_t top = (static_cast<uint64_t>(u[j + n]) << 32) | u[j + n - 1];
        uint64_t qhat = top / v[n - 1], rhat = top % v[n - 1];
        // qhat < kBase is tested first, so qhat * v[n - 2] cannot overflow; rhat < kBase when shifted.
        while (qhat >= kBase || qhat * v[n - 2] > ((rhat << 32) | u[j + n - 2])) {
            --qhat;
            rhat += v[n - 1];
            if (rhat >= kBase) break;
        }
        // u[j .. j+n] -= qhat * v
        uint64_t carry = 0;
        int64_t borrow = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const uint64_t product = qhat * v[i] + carry;
            carry = product >> 32;
            const int64_t t = static_cast<int64_t>(u[i + j]) - borrow - static_cast<int64_t>(product & 0xffffffffu);
            u[i + j] = static_cast<uint32_t>(t);
            borrow = t < 0 ? 1 : 0;
        }
        const int64_t t = static_cast<int64_t>(u[j + n]) - borrow - static_cast<int64_t>(carry);
        u[j + n] = static_cast<uint32_t>(t);
        if (t < 0) {   // qhat was one too large (rare): add v back
            --qhat;
            uint64_t c = 0;
            for (std::size_t i = 0; i < n; ++i) {
                const uint64_t sum = static_cast<uint64_t>(u[i + j]) + v[i] + c;
                u[i + j] = static_cast<uint32_t>(sum);
                c = sum >> 32;
            }
            u[j + n] = static_cast<uint32_t>(static_cast<uint64_t>(u[j + n]) + c);
        }
        q[j] = static_cast<uint32_t>(qhat);
    }
    std::vector<uint32_t> r(n, 0);   // the remainder is u[0 .. n), shifted back
    for (std::size_t i = 0; i < n; ++i)
        r[i] = s == 0 ? u[i] : (u[i] >> s) | (u[i + 1] << (32 - s));
    while (!q.empty() && q.back() == 0) q.pop_back();
    while (!r.empty() && r.back() == 0) r.pop_back();
    return {std::move(q), std::move(r)};
}

// ---- signed operations ----
inline Big fromInt64(int64_t v) {
    Big r;
    uint64_t u = v < 0 ? (0ULL - static_cast<uint64_t>(v)) : static_cast<uint64_t>(v);
    r.neg = v < 0;
    while (u) { r.mag.push_back(static_cast<uint32_t>(u)); u >>= 32; }
    r.trim();
    return r;
}
inline Big fromU64(uint64_t u) {
    Big r;
    while (u) { r.mag.push_back(static_cast<uint32_t>(u)); u >>= 32; }
    return r;
}
inline int cmp(const Big& x, const Big& y) {
    if (x.neg != y.neg) return x.neg ? -1 : 1;
    int c = cmpMag(x.mag, y.mag);
    return x.neg ? -c : c;
}
inline Big negate(Big x) { if (!x.isZero()) x.neg = !x.neg; return x; }
inline Big add(const Big& x, const Big& y) {
    Big r;
    if (x.neg == y.neg) { r.mag = addMag(x.mag, y.mag); r.neg = x.neg; }
    else {
        int c = cmpMag(x.mag, y.mag);
        if (c == 0) return Big{};
        if (c > 0) { r.mag = subMag(x.mag, y.mag); r.neg = x.neg; }
        else { r.mag = subMag(y.mag, x.mag); r.neg = y.neg; }
    }
    r.trim();
    return r;
}
inline Big sub(const Big& x, const Big& y) { return add(x, negate(y)); }
inline Big mul(const Big& x, const Big& y) {
    Big r; r.mag = mulMag(x.mag, y.mag); r.neg = (x.neg != y.neg); r.trim(); return r;
}
inline Big shr1(Big n) { n.mag = shiftRight1(n.mag); n.trim(); return n; }

// FLOOR division: q = floor(x/y), r = x - q*y with sign(r) == sign(y) (or r == 0). Matches native
// Integer //, % (runtime.hpp ifloordiv/imod): truncate, then adjust when r and y disagree in sign.
inline std::pair<Big, Big> divmodFloor(const Big& x, const Big& y) {
    auto qr = divmodMag(x.mag, y.mag);
    Big q; q.mag = qr.first; q.neg = (x.neg != y.neg); q.trim();
    Big r; r.mag = qr.second; r.neg = x.neg; r.trim();
    if (!r.isZero() && (r.neg != y.neg)) {
        q = sub(q, fromInt64(1));
        r = add(r, y);
    }
    return {q, r};
}

inline std::size_t bitLength(const Big& n) {
    if (n.mag.empty()) return 0;
    std::size_t top = n.mag.size() - 1;
    uint32_t hi = n.mag[top];
    std::size_t bits = top * 32;
    while (hi) { ++bits; hi >>= 1; }
    return bits;
}
inline bool toInt64(const Big& n, int64_t& out) {
    if (n.mag.size() > 2) return false;
    uint64_t u = 0;
    if (n.mag.size() >= 1) u = n.mag[0];
    if (n.mag.size() >= 2) u |= static_cast<uint64_t>(n.mag[1]) << 32;
    if (n.neg) {
        if (u > static_cast<uint64_t>(INT64_MAX) + 1) return false;
        out = static_cast<int64_t>(0ULL - u);
        return true;
    }
    if (u > static_cast<uint64_t>(INT64_MAX)) return false;
    out = static_cast<int64_t>(u);
    return true;
}
inline bool toUint64(const Big& n, uint64_t& out) {
    if (n.neg || n.mag.size() > 2) return false;
    uint64_t u = 0;
    if (n.mag.size() >= 1) u = n.mag[0];
    if (n.mag.size() >= 2) u |= static_cast<uint64_t>(n.mag[1]) << 32;
    out = u;
    return true;
}
// |n| * 2^bits
inline std::vector<uint32_t> shiftedLeft(const std::vector<uint32_t>& mag, std::size_t bits) {
    std::vector<uint32_t> out(bits / 32, 0);
    out.insert(out.end(), mag.begin(), mag.end());
    out.push_back(0);
    if (const unsigned shift = bits % 32)
        for (std::size_t i = out.size(); i-- > bits / 32;)
            out[i] = (out[i] << shift) | (i > bits / 32 ? out[i - 1] >> (32 - shift) : 0);
    return out;
}
// |n| / 2^bits, rounded down (trimmed).
inline std::vector<uint32_t> shiftedRight(const std::vector<uint32_t>& mag, std::size_t bits) {
    const std::size_t limbs = bits / 32;
    const unsigned shift = static_cast<unsigned>(bits % 32);
    if (limbs >= mag.size()) return {};
    std::vector<uint32_t> out(mag.begin() + static_cast<std::ptrdiff_t>(limbs), mag.end());
    if (shift != 0)
        for (std::size_t i = 0; i < out.size(); ++i)
            out[i] = (out[i] >> shift) | (i + 1 < out.size() ? out[i + 1] << (32 - shift) : 0);
    while (!out.empty() && out.back() == 0) out.pop_back();
    return out;
}
// The Float nearest to x / y, whatever the size of the operands. y must not be 0.
inline double ratio(const Big& x, const Big& y) {
    if (x.isZero()) return y.neg ? -0.0 : 0.0;   // IEEE, like Integer 0 / -1
    // Scale so that the whole quotient has 55 or 56 bits, more than a double holds, and let an inexact one
    // end in a 1: then the conversion rounds once, and correctly. A subnormal result holds fewer bits, so
    // keep only two below its last one (2^-1074); otherwise the conversion and ldexp would round twice.
    constexpr std::int64_t kSubnormalScale = 1076;
    const std::int64_t bitsOfQuotient =
        static_cast<std::int64_t>(bitLength(x)) - static_cast<std::int64_t>(bitLength(y));
    const std::int64_t scale = std::min(kSubnormalScale, 55 - bitsOfQuotient);
    Big dividend{false, scale > 0 ? shiftedLeft(x.mag, static_cast<std::size_t>(scale)) : x.mag};
    Big divisor{false, scale < 0 ? shiftedLeft(y.mag, static_cast<std::size_t>(-scale)) : y.mag};
    dividend.trim();
    divisor.trim();
    const auto [quotient, remainder] = divmodFloor(dividend, divisor);
    uint64_t bits = 0;
    toUint64(quotient, bits);
    if (!remainder.isZero()) bits |= 1;
    const int exponent = static_cast<int>(std::clamp<std::int64_t>(-scale, -100000, 100000));
    const double magnitude = std::ldexp(static_cast<double>(bits), exponent);
    return x.neg != y.neg ? -magnitude : magnitude;
}
inline double toDouble(const Big& n) { return ratio(n, fromU64(1)); }

// log2(base) when base is a power of two, else 0.
inline unsigned bitsPerDigit(int base) {
    return std::has_single_bit(static_cast<unsigned>(base)) ? static_cast<unsigned>(std::countr_zero(static_cast<unsigned>(base))) : 0;
}
// The largest power of `base` that fits in a limb, and how many digits it holds: text in any other base is
// converted a limb-sized chunk of digits at a time, so a conversion makes one pass over the magnitude per chunk
// instead of per digit (still quadratic in the length, about 9 times fewer passes for decimal).
inline std::pair<uint32_t, std::size_t> digitChunk(int base) {
    uint64_t power = static_cast<uint64_t>(base);
    std::size_t digits = 1;
    while (power * static_cast<uint64_t>(base) <= UINT32_MAX) { power *= static_cast<uint64_t>(base); ++digits; }
    return {static_cast<uint32_t>(power), digits};
}
// a = a * m + add, in place.
inline void mulAddSmall(std::vector<uint32_t>& a, uint32_t m, uint32_t add) {
    uint64_t carry = add;
    for (uint32_t& limb : a) {
        const uint64_t cur = static_cast<uint64_t>(limb) * m + carry;
        limb = static_cast<uint32_t>(cur);
        carry = cur >> 32;
    }
    if (carry) a.push_back(static_cast<uint32_t>(carry));
}

// The digits of n in `base` (2 to 36), quadratic in the length.
inline std::string toString(const Big& n, int base = 10) {
    if (n.isZero()) return "0";
    static const char* digits = "0123456789abcdefghijklmnopqrstuvwxyz";
    std::string s;   // least significant digit first
    const auto [chunk, perChunk] = digitChunk(base);
    std::vector<uint32_t> m = n.mag;
    while (!m.empty()) {
        uint32_t r = divSmallInPlace(m, chunk);
        // Every chunk but the most significant one is written with its leading zeros.
        for (std::size_t j = 0; j < perChunk && (r != 0 || !m.empty()); ++j) {
            s.push_back(digits[r % static_cast<uint32_t>(base)]);
            r /= static_cast<uint32_t>(base);
        }
    }
    if (n.neg) s.push_back('-');
    std::reverse(s.begin(), s.end());
    return s;
}
inline int digitVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}
// The magnitude written by the digits s[from, to) in `base`, all valid. Linear in the length for a base that
// is a power of two, quadratic for any other; throws once the magnitude passes the size limit.
inline std::vector<uint32_t> magnitudeOfDigits(const std::string& s, std::size_t from, std::size_t to, int base) {
    while (from < to && s[from] == '0') ++from;   // leading zeros add nothing, and must not count toward the limit
    std::vector<uint32_t> mag;
    if (const unsigned k = bitsPerDigit(base)) {
        std::size_t bit = 0;
        for (std::size_t i = to; i-- > from; bit += k) {
            if (bit / 32 >= mag.size()) {
                mag.push_back(0);
                checkSize(mag.size());
            }
            const auto d = static_cast<uint32_t>(digitVal(s[i]));
            mag[bit / 32] |= d << (bit % 32);
            if (bit % 32 + k > 32) mag.push_back(d >> (32 - bit % 32));   // a digit across two limbs
        }
    } else {
        const auto [chunk, perChunk] = digitChunk(base);
        for (std::size_t i = from; i < to;) {
            uint32_t value = 0, scale = 1;
            for (std::size_t j = 0; j < perChunk && i < to; ++j, ++i) {
                value = value * static_cast<uint32_t>(base) + static_cast<uint32_t>(digitVal(s[i]));
                scale *= static_cast<uint32_t>(base);
            }
            mulAddSmall(mag, scale, value);
            checkSize(mag.size());
        }
    }
    while (!mag.empty() && mag.back() == 0) mag.pop_back();
    checkSize(mag.size());
    return mag;
}
// Parse a signed integer literal. base == 0 auto-detects a 0x/0o/0b prefix (default 10); base 2..36
// parses in that base with no prefix. Surrounding whitespace is allowed; any other trailing text throws.
inline Big parseBig(const std::string& s, int base) {
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    bool neg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) { neg = (s[i] == '-'); ++i; }
    int b = base;
    if (base == 0) {
        b = 10;
        if (i + 1 < s.size() && s[i] == '0') {
            char c = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i + 1])));
            if (c == 'x') { b = 16; i += 2; }
            else if (c == 'o') { b = 8; i += 2; }
            else if (c == 'b') { b = 2; i += 2; }
        }
    }
    if (b < 2 || b > 36) throw KiritoError("int: base must be between 2 and 36");
    const std::size_t first = i;
    while (i < s.size() && digitVal(s[i]) >= 0 && digitVal(s[i]) < b) ++i;
    Big r;
    r.mag = magnitudeOfDigits(s, first, i, b);
    const bool any = i > first;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    if (!any || i != s.size()) throw KiritoError("int: invalid integer literal '" + s + "'");
    r.neg = neg && !r.isZero();
    return r;
}

inline Big powU64(Big base, uint64_t e) {
    // Early size guard: the result has ~ e * bitLength(base) bits. Throw up front rather than let the
    // square-and-multiply loop grind through O(n^2) squarings of ever-larger operands before the
    // per-mul checkSize finally trips (base in {0, ±1} stays bounded and is exempt).
    std::size_t bb = bitLength(base);
    if (bb >= 1 && !(base.mag.size() == 1 && base.mag[0] == 1) &&
        e > (static_cast<uint64_t>(kMaxLimbs) * 32) / bb + 1)
        throw KiritoError("int: pow result too large (exceeds size limit)");
    // base = odd * 2^twos, so base**e = odd**e * 2^(twos*e): the power of two is a shift, so a power of two
    // costs time linear in its size (2**n) and any other base multiplies only its odd part.
    std::size_t twos = 0;
    while (twos < bb && !((base.mag[twos / 32] >> (twos % 32)) & 1u)) ++twos;
    const bool negative = base.neg && (e & 1);
    const uint64_t e0 = e;
    Big odd{false, twos > 0 ? shiftedRight(base.mag, twos) : base.mag};
    Big result = fromInt64(1);
    while (e) {
        if (e & 1) result = mul(result, odd);
        e >>= 1;
        if (e) odd = mul(odd, odd);
    }
    if (twos > 0 && e0 > 0) {
        result.mag = shiftedLeft(result.mag, twos * static_cast<std::size_t>(e0));
        result.trim();
        checkSize(result.mag.size());
    }
    result.neg = negative && !result.isZero();
    return result;
}
inline Big modpow(const Big& base, const Big& exp, const Big& mod) {
    if (mod.isZero()) throw KiritoError("modpow: modulus is zero");
    if (exp.neg) throw KiritoError("modpow: negative exponent");
    Big result = divmodFloor(fromInt64(1), mod).second;   // 1 % mod (0 when |mod| == 1)
    Big b = divmodFloor(base, mod).second;
    Big e = exp;
    while (!e.isZero()) {
        if (e.mag[0] & 1) result = divmodFloor(mul(result, b), mod).second;
        e = shr1(e);
        if (!e.isZero()) b = divmodFloor(mul(b, b), mod).second;
    }
    return result;
}
inline Big gcd(Big a, Big b) {
    a.neg = false; b.neg = false;
    while (!b.isZero()) {
        Big r = divmodFloor(a, b).second;
        a = b; b = r;
    }
    return a;
}
inline Big isqrt(const Big& n) {
    if (n.neg) throw KiritoError("isqrt: negative operand");
    if (n.isZero()) return Big{};
    Big two = fromInt64(2), one = fromInt64(1);
    Big x = powU64(two, (bitLength(n) + 2) / 2);   // an overestimate of sqrt(n)
    while (true) {
        Big y = divmodFloor(add(x, divmodFloor(n, x).first), two).first;   // (x + n/x) / 2
        if (cmp(y, x) >= 0) break;
        x = y;
    }
    while (cmp(mul(x, x), n) > 0) x = sub(x, one);
    return x;
}
// modular inverse of a mod m (m >= 2), via the extended Euclidean algorithm. Throws if not coprime.
inline Big modinv(const Big& a, const Big& m) {
    Big two = fromInt64(2), one = fromInt64(1);
    if (m.neg || cmp(m, two) < 0) throw KiritoError("modinv: modulus must be >= 2");
    Big oldR = divmodFloor(a, m).second, r = m;
    Big oldS = one, s = Big{};
    while (!r.isZero()) {
        Big q = divmodFloor(oldR, r).first;
        Big t = sub(oldR, mul(q, r)); oldR = r; r = t;
        t = sub(oldS, mul(q, s)); oldS = s; s = t;
    }
    if (cmp(oldR, one) != 0) throw KiritoError("modinv: arguments are not coprime (no inverse exists)");
    return divmodFloor(oldS, m).second;   // normalize into [0, m)
}
// log2 |x| (-inf for 0), for a magnitude of any size: from its top 64 bits.
inline double log2Magnitude(const Big& x) {
    const std::size_t bits = bitLength(x);
    const std::size_t dropped = bits > 64 ? bits - 64 : 0;
    uint64_t top = 0;
    toUint64(Big{false, shiftedRight(x.mag, dropped)}, top);
    return std::log2(static_cast<double>(top)) + static_cast<double>(dropped);
}
// Throws the size-limit error at once when a product of `factors` factors, each at least 2^log2Smallest, is
// certain to pass the limit: without it factorial(10**9) multiplied for minutes before failing (powU64 has
// the same guard). The estimate is a lower bound on the bit length, so no result that fits is refused.
inline void checkProductSize(double factors, double log2Smallest, const char* who) {
    if (factors > 0.0 && log2Smallest > 0.0 &&
        factors * log2Smallest > static_cast<double>(kMaxLimbs) * 32.0 + 64.0)
        throw KiritoError(std::string(who) + ": result too large (exceeds size limit)");
}
// r * small, for a small factor that fits 64 bits.
inline Big mulU64(const Big& r, uint64_t small) { return mul(r, fromU64(small)); }
// r / d for a d that divides r exactly.
inline Big divExactU64(const Big& r, uint64_t d) { return divmodFloor(r, fromU64(d)).first; }

inline Big factorial(int64_t n) {
    if (n < 0) throw KiritoError("factorial: not defined for negatives");
    // n! >= (n/e)^n
    if (n > 0) checkProductSize(static_cast<double>(n), std::log2(static_cast<double>(n) / std::numbers::e), "factorial");
    Big r = fromInt64(1);
    for (int64_t i = 2; i <= n; ++i) { r = mulU64(r, static_cast<uint64_t>(i)); checkSize(r.mag.size()); }
    return r;
}
// The number of factors k of perm/comb as a 64-bit count, once k is known to be at most n. A k beyond 64
// bits with n - k + 1 >= 2 has a result far past the size limit.
inline uint64_t factorCount(const Big& k, const char* who) {
    uint64_t count = 0;
    if (!toUint64(k, count)) throw KiritoError(std::string(who) + ": result too large (exceeds size limit)");
    return count;
}
// n * (n-1) * ... * (n-k+1), for any n >= 0.
inline void checkCounts(const char* who, const Big& n, const Big& k) {
    checkCombPermCounts(who, n, k, [](const Big& c) { return c.neg; }, [](const Big& c) { return toString(c); });
}
inline Big perm(const Big& n, const Big& k) {
    checkCounts("perm", n, k);
    if (cmp(k, n) > 0) return Big{};
    // The top floor(k/2) factors are each at least n - floor(k/2) + 1.
    const Big half = shr1(k);
    checkProductSize(toDouble(half), log2Magnitude(add(sub(n, half), fromInt64(1))), "perm");
    const uint64_t count = factorCount(k, "perm");
    Big r = fromInt64(1), factor = n;
    for (uint64_t i = 0; i < count; ++i) {
        r = mul(r, factor);
        checkSize(r.mag.size());
        factor = sub(factor, fromInt64(1));
    }
    return r;
}
// The binomial coefficient, for any n >= 0: k is replaced by n - k when that is smaller.
inline Big comb(const Big& n, Big k) {
    checkCounts("comb", n, k);
    if (cmp(k, n) > 0) return Big{};
    const Big rest = sub(n, k);
    if (cmp(rest, k) < 0) k = rest;
    if (k.isZero()) return fromInt64(1);
    // comb(n, k) >= (n/k)^k for k <= n/2
    checkProductSize(toDouble(k), log2Magnitude(n) - log2Magnitude(k), "comb");
    const uint64_t count = factorCount(k, "comb");
    Big r = fromInt64(1), factor = sub(n, k);
    for (uint64_t i = 1; i <= count; ++i) {
        factor = add(factor, fromInt64(1));   // n - k + i
        r = divExactU64(mul(r, factor), i);   // exact: the running value is comb(n - k + i, i)
        checkSize(r.mag.size());
    }
    return r;
}

// ---- randomness (OS CSPRNG) for primality ----
// Throws if the OS entropy source is unavailable rather than proceeding with an unfilled buffer —
// a predictable "random" prime or a fixed Miller-Rabin base would silently defeat both callers, so
// they fail loudly instead. (The deterministic isprime needs no randomness and still works.)
inline Big randomBits(int bits) {
    if (bits <= 0) return Big{};
    std::size_t limbs = (static_cast<std::size_t>(bits) + 31) / 32;
    Big n; n.mag.assign(limbs, 0);
    if (!randcompat::fillRandom(n.mag.data(), limbs * 4))
        throw KiritoError("int: OS secure random source unavailable (needed for primality/randomprime)");
    int top = bits & 31;
    if (top != 0) n.mag[limbs - 1] &= ((1u << top) - 1);
    n.trim();
    return n;
}
inline Big randomBelow(const Big& n) {   // uniform [0, n), rejection sampling
    std::size_t bits = bitLength(n);
    while (true) {
        Big r = randomBits(static_cast<int>(bits));
        if (cmp(r, n) < 0) return r;
    }
}
inline Big randomInRange(const Big& lo, const Big& hi) {   // [lo, hi]
    return add(lo, randomBelow(add(sub(hi, lo), fromInt64(1))));
}

// ---- AKS deterministic primality ----------------------------------------------------------------
// Efficient AKS: deterministic and polynomial-time (replaces the old naive O(sqrt n) trial division).
// The hot path is polynomial arithmetic in (Z/nZ)[x]/(x^r - 1). Coefficients use native u64/u128 when
// n fits in 64 bits (every native Integer, and the whole practical range) and fall back to Big for
// larger n. The AKS ring degree r is O((log n)^5) in the worst case, so an infeasibly-large n would
// allocate an unbounded polynomial: a `maxdegree` guard bounds r and fails fast with a clear
// KiritoError instead of OOMing (a resource backstop like kMaxLimbs, never a silent degradation).
// AKS remains far slower than the probabilistic isprobableprime; it is the deterministic, exact test.

inline constexpr uint64_t kAksDefaultMaxDegree = 1u << 20;  // sane, very high: realistic inputs never reach it

inline uint64_t mulmodU64(uint64_t a, uint64_t b, uint64_t m) {
    return wide::mulMod(a, b, m);
}
inline uint64_t gcdU64(uint64_t a, uint64_t b) { while (b) { uint64_t t = a % b; a = b; b = t; } return a; }

// Multiplicative order of a modulo r (requires gcd(a,r) == 1). Returns the order, UINT64_MAX if it
// exceeds `cap` (the caller only needs to know whether ord > target), or 0 if a is not invertible.
inline uint64_t multiplicativeOrderModR(uint64_t a, uint64_t r, uint64_t cap) {
    a %= r;
    if (a == 0) return 0;
    uint64_t k = 0, cur = 1;
    do {
        cur = mulmodU64(cur, a, r);
        ++k;
        if (k > cap) return UINT64_MAX;
    } while (cur != 1);
    return k;
}

inline uint64_t eulerPhiU64(uint64_t r) {
    uint64_t result = r, m = r;
    for (uint64_t p = 2; p <= m / p; ++p)
        if (m % p == 0) { while (m % p == 0) m /= p; result -= result / p; }
    if (m > 1) result -= result / m;
    return result;
}

// ceil(sqrt(v)); v is bounded by phi(r) <= maxdegree, so the linear loop is short.
inline uint64_t ceilSqrtU64(uint64_t v) {
    if (v <= 1) return v;
    uint64_t x = 1;
    while (x <= v / x && x * x < v) ++x;   // x <= v/x guards x*x overflow
    return x;
}

// n == a^b for some integers a >= 2, b >= 2 ?  (composite-detecting AKS step 1)
inline bool isPerfectPower(const Big& n) {
    std::size_t bits = bitLength(n);
    Big one = fromInt64(1);
    for (std::size_t b = 2; b <= bits; ++b) {
        Big lo = fromInt64(2), hi = powU64(fromInt64(2), static_cast<uint64_t>(bits / b + 1));
        while (cmp(lo, hi) <= 0) {
            Big mid = shr1(add(lo, hi));                      // floor((lo+hi)/2)
            Big p = one; bool over = false;                  // p = mid^b, early-exit once p > n
            for (std::size_t i = 0; i < b; ++i) { p = mul(p, mid); if (cmp(p, n) > 0) { over = true; break; } }
            int c = over ? 1 : cmp(p, n);
            if (c == 0) return true;
            if (c < 0) lo = add(mid, one); else hi = sub(mid, one);
        }
    }
    return false;
}

// n mod r as a native u64 (r fits u64; the remainder is < r so it always fits).
inline uint64_t modU64(const Big& n, uint64_t r) {
    Big rem = divmodFloor(n, fromU64(r)).second;
    uint64_t t = 0;
    toUint64(rem, t);
    return t;
}

// Smallest r with ord_r(n) > (bitLength n)^2 (a safe over-approximation of (log2 n)^2). Throws if r
// would exceed maxdegree. Non-coprime r are skipped; a small factor is caught by the gcd step.
inline uint64_t findAksR(const Big& n, uint64_t maxdegree) {
    uint64_t L = static_cast<uint64_t>(bitLength(n));
    uint64_t target = L * L;
    for (uint64_t r = 2;; ++r) {
        if (r > maxdegree)
            throw KiritoError("isprimeaks: input too large for deterministic AKS (ring degree r exceeds maxdegree)");
        uint64_t nr = modU64(n, r);
        if (nr == 0 || gcdU64(nr, r) != 1) continue;         // r shares a factor with n
        if (multiplicativeOrderModR(nr, r, target) == UINT64_MAX) return r;  // ord_r(n) > target
    }
}

// Modular-arithmetic policies for the polynomial ring coefficients (SSOT: one poly engine, two backends).
struct ModU64 {
    using T = uint64_t;
    uint64_t n;
    T zero() const { return 0; }
    T one() const { return 1 % n; }
    bool isZero(T x) const { return x == 0; }
    bool eq(T x, T y) const { return x == y; }
    T fromU64v(uint64_t v) const { return v % n; }
    T add(T x, T y) const { return x >= n - y ? x - (n - y) : x + y; }   // both below n; x + y could overflow
    T mul(T x, T y) const { return mulmodU64(x, y, n); }
};
struct ModBig {
    using T = Big;
    Big n;
    T zero() const { return Big{}; }
    T one() const { return divmodFloor(fromInt64(1), n).second; }
    bool isZero(const T& x) const { return x.isZero(); }
    bool eq(const T& x, const T& y) const { return cmp(x, y) == 0; }
    T fromU64v(uint64_t v) const { return divmodFloor(bigint::fromU64(v), n).second; }
    T add(const T& x, const T& y) const { return divmodFloor(bigint::add(x, y), n).second; }
    T mul(const T& x, const T& y) const { return divmodFloor(bigint::mul(x, y), n).second; }
};

// Multiply two length-r polynomials in the cyclotomic ring (indices wrap mod r), coefficients mod n.
template <class Mod>
std::vector<typename Mod::T> aksPolyMul(const Mod& M, const std::vector<typename Mod::T>& x,
                                        const std::vector<typename Mod::T>& y, std::size_t r) {
    using T = typename Mod::T;
    std::vector<T> out(r, M.zero());
    for (std::size_t i = 0; i < r; ++i) {
        if (M.isZero(x[i])) continue;
        for (std::size_t j = 0; j < r; ++j) {
            if (M.isZero(y[j])) continue;
            std::size_t k = i >= r - j ? i - (r - j) : i + j;
            out[k] = M.add(out[k], M.mul(x[i], y[j]));
        }
    }
    return out;
}

// The AKS congruence: (x + a)^n == x^(n mod r) + a  in (Z/nZ)[x]/(x^r - 1) ?
template <class Mod>
bool aksCongruenceHolds(const Mod& M, const Big& n, std::size_t r, uint64_t a) {
    using T = typename Mod::T;
    const std::size_t nModR = static_cast<std::size_t>(modU64(n, r));   // below r
    std::vector<T> base(r, M.zero());
    base[0] = M.fromU64v(a);
    base[1] = M.add(base[1], M.one());                       // + x  (r >= 2 here)
    std::vector<T> result(r, M.zero());
    result[0] = M.one();                                     // result = 1
    std::size_t nb = bitLength(n);
    for (std::size_t bit = nb; bit-- > 0;) {                 // result = base^n, square-and-multiply
        result = aksPolyMul(M, result, result, r);
        if ((n.mag[bit >> 5] >> (bit & 31)) & 1u) result = aksPolyMul(M, result, base, r);
    }
    std::vector<T> rhs(r, M.zero());                         // rhs = x^(n mod r) + a
    rhs[nModR] = M.add(rhs[nModR], M.one());
    rhs[0] = M.add(rhs[0], M.fromU64v(a));
    for (std::size_t i = 0; i < r; ++i) if (!M.eq(result[i], rhs[i])) return false;
    return true;
}

inline bool isPrimeU64(uint64_t n) {
    if (n < 2) return false;
    if (n < 4) return true;              // 2, 3
    if ((n & 1) == 0) return false;
    if (n % 3 == 0) return false;
    for (uint64_t i = 5; i <= n / i; i += 6)   // i <= n/i avoids i*i overflow
        if (n % i == 0 || n % (i + 2) == 0) return false;
    return true;
}
// Deterministic primality: the naive O(sqrt n) trial division. A tight native uint64 loop when the
// value fits int64 (the common, optimal case); BigInt-arithmetic trial division as a correct — if
// slow — fallback for larger values. `isprime` uses this; the deterministic polynomial-time AKS test
// (`isPrimeAKS`, exposed as `isprimeaks`) is a separate, far-slower option.
inline bool isPrimeExact(const Big& n) {
    uint64_t v;
    if (toUint64(n, v)) return isPrimeU64(v);
    if (n.neg) return false;
    if ((n.mag[0] & 1) == 0) return false;
    Big two = fromInt64(2), i = fromInt64(3), limit = isqrt(n);
    while (cmp(i, limit) <= 0) {
        if (divmodFloor(n, i).second.isZero()) return false;
        i = add(i, two);
    }
    return true;
}

inline bool isPrimeAKS(const Big& n, uint64_t maxdegree = kAksDefaultMaxDegree) {
    if (n.neg) return false;
    int64_t v;
    if (toInt64(n, v) && v < 2) return false;                // 0, 1 (and negatives, already handled)
    Big two = fromInt64(2), three = fromInt64(3);
    if (cmp(n, two) == 0 || cmp(n, three) == 0) return true;
    if ((n.mag[0] & 1) == 0) return false;                   // even and > 2
    if (isPerfectPower(n)) return false;                     // step 1
    uint64_t r = findAksR(n, maxdegree);                     // step 2
    for (uint64_t a = 2; a <= r; ++a) {                      // step 3: 1 < gcd(a, n) < n => composite
        if (cmp(n, fromU64(a)) <= 0) break;                  // a >= n; step 4 handles n <= r
        if (gcdU64(modU64(n, a), a) > 1) return false;
    }
    if (cmp(n, fromU64(r)) <= 0) return true;                // step 4: n <= r => prime
    uint64_t s = ceilSqrtU64(eulerPhiU64(r));                // step 5: check a = 1..floor(sqrt(phi(r))*log2 n)
    uint64_t L = static_cast<uint64_t>(bitLength(n));
    uint64_t lim;
    if (__builtin_mul_overflow(s, L, &lim)) lim = UINT64_MAX;
    const std::size_t ring = toSize(r);   // a ring too big for memory fails to allocate, it never wraps
    uint64_t nU64 = 0;
    if (toUint64(n, nU64)) {
        ModU64 M{nU64};
        for (uint64_t a = 1; a <= lim; ++a) if (!aksCongruenceHolds(M, n, ring, a)) return false;
    } else {
        ModBig M{n};
        for (uint64_t a = 1; a <= lim; ++a) if (!aksCongruenceHolds(M, n, ring, a)) return false;
    }
    return true;
}
// Probabilistic primality: Miller-Rabin with `rounds` random bases from the OS CSPRNG.
inline bool isProbablePrime(const Big& n, int64_t rounds) {
    if (n.neg) return false;
    Big one = fromInt64(1), two = fromInt64(2), three = fromInt64(3);
    if (cmp(n, two) < 0) return false;
    if (cmp(n, three) <= 0) return true;
    if ((n.mag[0] & 1) == 0) return false;
    static const uint32_t small[] = {3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37};
    for (uint32_t p : small) {
        Big bp = fromInt64(p);
        if (cmp(n, bp) == 0) return true;
        if (divmodFloor(n, bp).second.isZero()) return false;
    }
    Big nm1 = sub(n, one), nm2 = sub(n, two), d = nm1;
    int s = 0;
    while ((d.mag[0] & 1) == 0) { d = shr1(d); ++s; }
    for (int64_t i = 0; i < rounds; ++i) {
        Big a = randomInRange(two, nm2);
        Big x = modpow(a, d, n);
        if (cmp(x, one) == 0 || cmp(x, nm1) == 0) continue;
        bool composite = true;
        for (int r = 1; r < s; ++r) {
            x = modpow(x, two, n);
            if (cmp(x, nm1) == 0) { composite = false; break; }
        }
        if (composite) return false;
    }
    return true;
}
inline Big randomPrime(int bits, int64_t rounds) {
    if (bits < 2) throw KiritoError("randomprime: bits must be >= 2");
    while (true) {
        Big n = randomBits(bits);
        n.mag.resize((static_cast<std::size_t>(bits) + 31) / 32, 0);
        n.mag[(static_cast<std::size_t>(bits) - 1) >> 5] |= (1u << ((bits - 1) & 31));   // top bit -> exact bit length
        n.mag[0] |= 1u;                                                                  // odd
        n.trim();
        if (isProbablePrime(n, rounds)) return n;
    }
}

// The hash of an integer: an Integer's within the int64 range, else the one an equal whole Float also has.
inline HashValue hashValue(const Big& v) {
    int64_t small;
    if (toInt64(v, small)) return hashmix::hashInt(small);
    return hashmix::hashWideInteger(v.neg, v.mag);
}
// Whether `f` is a finite whole Float of exactly the value `v`, compared exactly: every Float of magnitude
// 2^53 or more is whole, so 1e20 equals 10**20 (F07-2).
inline bool equalsFloat(const Big& v, double f) {
    if (!std::isfinite(f) || f != std::trunc(f)) return false;
    Big exact{f < 0.0, integralDoubleMagnitude(f)};
    exact.trim();
    return cmp(v, exact) == 0;
}

}  // namespace bigint

// ------------------------------------------------------------------- the BigInt value

class BigIntVal : public NativeClass<BigIntVal> {
public:
    static constexpr const char* kTypeName = "BigInt";
    bigint::Big val;
    bool initialized_ = false;  // true once a value is fully built; guards _setstate_ (see below)

    BigIntVal() = default;                                    // empty shell for serialize/dump reconstruction
    explicit BigIntVal(bigint::Big v) : val(std::move(v)) { initialized_ = true; }

    bool truthy() const override { return !val.isZero(); }
    std::size_t nativeBytes() const override { return val.mag.capacity() * sizeof(uint32_t); }
    std::string str(StringifyCtx&) const override { return bigint::toString(val, 10); }

    bool hashable() const override { return true; }
    HashValue hash() const override { return bigint::hashValue(val); }
    // A Bool is not a number: like `1 == True`, `int.big(1) == True` is False.
    bool equals(const ObjectArena&, const Object& other) const override {
        if (const auto* b = dynamic_cast<const BigIntVal*>(&other)) return bigint::cmp(val, b->val) == 0;
        if (other.kind() == ValueKind::Integer)
            return bigint::cmp(val, bigint::fromInt64(static_cast<const IntVal&>(other).value())) == 0;
        if (other.kind() == ValueKind::Float) return bigint::equalsFloat(val, static_cast<const FloatVal&>(other).value());
        return false;
    }

    std::vector<std::string> inspectMembers() const override {
        return {"modpow(exponent, modulus) -> BigInt", "isprime() -> Bool",
                "isprimeaks(maxdegree = 1048576) -> Bool", "isprobableprime(rounds = 40) -> Bool",
                "bitlength() -> Integer", "toint() -> Integer"};
    }

    Handle binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) override;
    Handle unary(KiritoVM& vm, UnOp op, Handle self) override;
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
};

namespace bigint {

inline Handle make(KiritoVM& vm, Big v) { return vm.alloc(std::make_unique<BigIntVal>(std::move(v))); }

// Coerce a BigInt or a native Integer/Bool to a Big (numbers are exact; a Float/other throws).
inline Big coerce(KiritoVM& vm, Handle h, const char* who) {
    const Object& o = vm.arena().deref(h);
    if (const auto* b = dynamic_cast<const BigIntVal*>(&o)) return b->val;
    if (o.kind() == ValueKind::Integer) return fromInt64(static_cast<const IntVal&>(o).value());
    if (o.kind() == ValueKind::Bool) return fromInt64(static_cast<const BoolVal&>(o).value() ? 1 : 0);
    throwArgExpects(who, "a BigInt or Integer", o);
}
inline int64_t coerceInt(KiritoVM& vm, Handle h, const char* who) {
    Big b = coerce(vm, h, who);
    int64_t v;
    if (!toInt64(b, v)) throw KiritoError(std::string(who) + " is too large to use here");
    return v;
}
// base ** exp for a NON-negative exp (precondition exp >= 0). The single implementation shared by the
// `**` operator (powOp) and the `int.pow` module fn, so both agree on the trivial-base short-circuits
// (0**huge = 0, (±1)**huge by parity) instead of one returning the exact answer while the other throws
// "exponent too large" for the same inputs.
inline Handle powNonNeg(KiritoVM& vm, const Big& base, const Big& exp) {
    uint64_t e;
    if (!toUint64(exp, e)) {   // exponent exceeds uint64: only trivial bases have a representable result
        if (base.isZero()) return make(vm, Big{});                     // 0**n = 0 (n > 0 here)
        if (base.mag.size() == 1 && base.mag[0] == 1)                  // (±1)**e: 1, or -1 for odd e
            return make(vm, fromInt64((!base.neg || exp.mag.empty() || !(exp.mag[0] & 1)) ? 1 : -1));
        throw KiritoError("pow: exponent too large");
    }
    return make(vm, powU64(base, e));
}
// 1 / base**e, correctly rounded, for a nonzero base and e > 0. A result below half the smallest subnormal
// is ±0.0 without computing base**e: |base| >= 2^(bitLength - 1), so (bitLength - 1) * e >= 1075 means
// 1 / |base|**e <= 2^-1075, which rounds to zero (a tie goes to the even 0).
inline double reciprocalPower(const Big& base, const Big& e) {
    const bool oddExponent = !e.mag.empty() && (e.mag[0] & 1u);
    const bool negativeResult = base.neg && oddExponent;
    if (base.mag.size() == 1 && base.mag[0] == 1) return negativeResult ? -1.0 : 1.0;
    const uint64_t halvings = bitLength(base) - 1;   // >= 1 here
    uint64_t count = 0;
    if (!toUint64(e, count) || count > 1074 / halvings) return negativeResult ? -0.0 : 0.0;
    return ratio(fromU64(1), powU64(base, count));
}
inline Handle powOp(KiritoVM& vm, const Big& base, const Big& exp) {
    if (exp.neg) {
        // Mirror native Integer**negInt / Float**neg exactly (runtime.hpp): 0**-n is undefined, throw
        // the same message rather than letting std::pow return a silent inf (A08-1).
        if (base.isZero()) throw KiritoError("zero cannot be raised to a negative power");
        return vm.makeFloat(reciprocalPower(base, negate(exp)));   // Float, like Integer**negInt
    }
    return powNonNeg(vm, base, exp);
}

}  // namespace bigint

// The native-binding idiom: bound-method lambdas take vm/self params that intentionally shadow the
// enclosing scope's (same VM, by design). Silence -Wshadow here as the other stdlib glue does.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

inline Handle BigIntVal::binary(KiritoVM& vm, BinOp op, Handle, Handle rhs) {
    using namespace bigint;
    // An operator takes a BigInt or an Integer on the right, never a Bool (a Bool is not a number, as for
    // Integer and Bits); only the int module's functions accept a Bool argument (coerce).
    const Object& r = vm.arena().deref(rhs);
    if (r.kind() != ValueKind::Integer && !dynamic_cast<const BigIntVal*>(&r))
        throw unsupportedBinaryError("BigInt", op, r.typeName());
    const Big b = coerce(vm, rhs, "BigInt operand");
    switch (op) {
        case BinOp::Add: return make(vm, add(val, b));
        case BinOp::Sub: return make(vm, sub(val, b));
        case BinOp::Mul: return make(vm, mul(val, b));
        case BinOp::FloorDiv:
            if (b.isZero()) throw KiritoError("integer division by zero");
            return make(vm, divmodFloor(val, b).first);
        case BinOp::Mod:
            if (b.isZero()) throw KiritoError("integer modulo by zero");
            return make(vm, divmodFloor(val, b).second);
        case BinOp::Div:                                    // true division -> Float (language-wide rule)
            if (b.isZero()) throw KiritoError("division by zero");
            return vm.makeFloat(ratio(val, b));
        case BinOp::Pow: return powOp(vm, val, b);
        case BinOp::Eq: return vm.makeBool(cmp(val, b) == 0);
        case BinOp::Ne: return vm.makeBool(cmp(val, b) != 0);
        case BinOp::Lt: return vm.makeBool(cmp(val, b) < 0);
        case BinOp::Le: return vm.makeBool(cmp(val, b) <= 0);
        case BinOp::Gt: return vm.makeBool(cmp(val, b) > 0);
        case BinOp::Ge: return vm.makeBool(cmp(val, b) >= 0);
        default: break;
    }
    throw unsupportedBinaryError("BigInt", op, r.typeName());
}

inline Handle BigIntVal::unary(KiritoVM& vm, UnOp op, Handle) {
    if (op == UnOp::Neg) return bigint::make(vm, bigint::negate(val));
    throw unsupportedUnaryError("BigInt", op);
}

inline Handle BigIntVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    using namespace bigint;
    auto selfVal = [](KiritoVM& vm, Handle self) -> const Big& {
        return static_cast<BigIntVal&>(vm.arena().deref(self)).val;
    };
    if (name == "modpow")
        return makeMethod(vm, "modpow", {"exponent", "modulus"},
            [self, selfVal](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                Args(vm, a, "modpow").require(2);
                return make(vm, modpow(selfVal(vm, self), coerce(vm, a[0], "modpow exponent"),
                                       coerce(vm, a[1], "modpow modulus")));
            }, std::vector<Handle>{self});
    if (name == "isprime")
        return makeMethod(vm, "isprime", {},
            [self, selfVal](KiritoVM& vm, std::span<const Handle>) -> Handle {
                return vm.makeBool(isPrimeExact(selfVal(vm, self)));   // deterministic trial division
            }, std::vector<Handle>{self});
    if (name == "isprimeaks") {
        RootScope rs(vm);
        std::vector<NativeParam> sig;
        sig.emplace_back("maxdegree", "Integer",
                         rs.add(vm.makeInt(static_cast<int64_t>(kAksDefaultMaxDegree))));
        return vm.alloc(std::make_unique<NativeFunction>(
            "isprimeaks", std::move(sig), "Bool",
            [self, selfVal](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                int64_t md = Value(vm, a[0]).asInt("isprimeaks maxdegree");
                if (md < 2) throw KiritoError("isprimeaks: maxdegree must be >= 2");
                return vm.makeBool(isPrimeAKS(selfVal(vm, self), static_cast<uint64_t>(md)));
            },
            std::vector<Handle>{self}));
    }
    if (name == "isprobableprime") {
        RootScope rs(vm);
        std::vector<NativeParam> sig;
        sig.emplace_back("rounds", "Integer", rs.add(vm.makeInt(40)));  // interned today; don't rely on it
        return vm.alloc(std::make_unique<NativeFunction>(
            "isprobableprime", std::move(sig), "Bool",
            [self, selfVal](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                int64_t rounds = Value(vm, a[0]).asInt("rounds");
                if (rounds < 1) throw KiritoError("isprobableprime: rounds must be >= 1");
                return vm.makeBool(isProbablePrime(selfVal(vm, self), rounds));
            },
            std::vector<Handle>{self}));
    }
    if (name == "bitlength")
        return makeMethod(vm, "bitlength", {},
            [self, selfVal](KiritoVM& vm, std::span<const Handle>) -> Handle {
                return vm.makeInt(static_cast<int64_t>(bitLength(selfVal(vm, self))));
            }, std::vector<Handle>{self});
    if (name == "toint")
        return makeMethod(vm, "toint", {},
            [self, selfVal](KiritoVM& vm, std::span<const Handle>) -> Handle {
                int64_t v;
                if (!toInt64(selfVal(vm, self), v)) throw KiritoError("toint: value does not fit in a native Integer");
                return vm.makeInt(v);
            }, std::vector<Handle>{self});
    // serialization: a BigInt round-trips as its decimal String.
    if (name == "_getstate_")
        return makeMethod(vm, "_getstate_", {},
            [self, selfVal](KiritoVM& vm, std::span<const Handle>) -> Handle {
                return vm.makeString(toString(selfVal(vm, self), 10));
            }, std::vector<Handle>{self});
    if (name == "_setstate_")
        return makeMethod(vm, "_setstate_", {"state"},
            [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                Args(vm, a, "_setstate_").require(1);
                auto& b = static_cast<BigIntVal&>(vm.arena().deref(self));
                // BigInt is immutable + hashable (a Dict/Set key). _setstate_ is the deserializer's
                // alloc(empty) -> _setstate_ path only; re-homing an established value in place would
                // change its hash inside a live bucket and corrupt any container keyed on it. One-shot
                // (mirrors DateTime/Bytes._setstate_).
                if (b.initialized_)
                    throw KiritoError("BigInt _setstate_: cannot re-initialize an established BigInt "
                                      "(it is immutable once built)");
                b.val = parseBig(Value(vm, a[0]).asStringRef("BigInt state"), 10);
                b.initialized_ = true;
                return vm.none();
            }, std::vector<Handle>{self});
    return Object::getAttr(vm, self, name);
}

// ------------------------------------------------------------------- the `int` module
class IntModule : public NativeModule {
public:
    std::string name() const override { return "int"; }

    void setup(ModuleBuilder& m) override {
        using namespace bigint;
        KiritoVM& vm = m.vm();

        vm.registerDeserializer("BigInt", [](KiritoVM& v, Handle) -> Handle {
            return v.alloc(std::make_unique<BigIntVal>());
        });

        // Constructors / converters.
        auto construct = [](KiritoVM& vm, Handle h) -> Big {
            const Object& o = vm.arena().deref(h);
            if (const auto* b = dynamic_cast<const BigIntVal*>(&o)) return b->val;
            if (o.kind() == ValueKind::Integer) return fromInt64(static_cast<const IntVal&>(o).value());
            if (o.kind() == ValueKind::Bool) return fromInt64(static_cast<const BoolVal&>(o).value() ? 1 : 0);
            if (o.kind() == ValueKind::String) return parseBig(static_cast<const StrVal&>(o).value(), 0);
            throwArgExpects("BigInt", "an Integer, a String, or a BigInt", o);
        };
        m.fn("BigInt", {{"value"}}, "BigInt", [construct](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return make(vm, construct(vm, Args(vm, a, "BigInt")[0].handle()));
        });
        m.fn("big", {{"value"}}, "BigInt", [construct](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return make(vm, construct(vm, Args(vm, a, "big")[0].handle()));
        });
        m.fn("fromstring", {{"s", "String"}, {"base", "Integer", vm.makeInt(10)}}, "BigInt",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "fromstring");
            int64_t base = args[1].asInt("fromstring base");
            if (base < 2 || base > 36) throw KiritoError("fromstring: base must be between 2 and 36");
            return make(vm, parseBig(args[0].asStringRef("fromstring s"), static_cast<int>(base)));
        });

        // Integer math (exact/unbounded analogues of the int64 `math` builtins).
        m.fn("gcd", {{"a"}, {"b"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "gcd");
            const Big x = coerce(vm, args[0].handle(), "gcd a"), y = coerce(vm, args[1].handle(), "gcd b");
            return make(vm, gcd(x, y));
        });
        m.fn("lcm", {{"a"}, {"b"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "lcm");
            Big x = coerce(vm, args[0].handle(), "lcm a"), y = coerce(vm, args[1].handle(), "lcm b");
            if (x.isZero() || y.isZero()) return make(vm, Big{});
            Big g = gcd(x, y);
            Big r = mul(divmodFloor(x, g).first, y);
            r.neg = false;   // lcm is non-negative
            return make(vm, r);
        });
        m.fn("factorial", {{"n"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return make(vm, factorial(coerceInt(vm, Args(vm, a, "factorial")[0].handle(), "factorial n")));
        });
        m.fn("comb", {{"n"}, {"k"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "comb");
            return make(vm, comb(coerce(vm, args[0].handle(), "comb n"), coerce(vm, args[1].handle(), "comb k")));
        });
        m.fn("perm", {{"n"}, {"k"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "perm");
            return make(vm, perm(coerce(vm, args[0].handle(), "perm n"), coerce(vm, args[1].handle(), "perm k")));
        });
        m.fn("isqrt", {{"n"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return make(vm, isqrt(coerce(vm, Args(vm, a, "isqrt")[0].handle(), "isqrt n")));
        });
        m.fn("abs", {{"n"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Big n = coerce(vm, Args(vm, a, "abs")[0].handle(), "abs n");
            n.neg = false;
            return make(vm, n);
        });
        m.fn("pow", {{"base"}, {"exp"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "pow");
            Big exp = coerce(vm, args[1].handle(), "pow exp");
            if (exp.neg) throw KiritoError("int.pow: negative exponent (use ** for a Float, or modpow for modular)");
            Big base = coerce(vm, args[0].handle(), "pow base");
            // Same power engine as `**` (powNonNeg): 0**huge / (±1)**huge return the exact result rather
            // than throwing, so int.pow and the operator can never disagree.
            return powNonNeg(vm, base, exp);
        });
        m.fn("modpow", {{"base"}, {"exp"}, {"mod"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "modpow");
            return make(vm, modpow(coerce(vm, args[0].handle(), "modpow base"),
                                   coerce(vm, args[1].handle(), "modpow exp"),
                                   coerce(vm, args[2].handle(), "modpow mod")));
        });
        m.fn("modinv", {{"a"}, {"m"}}, "BigInt", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "modinv");
            const Big x = coerce(vm, args[0].handle(), "modinv a"), m = coerce(vm, args[1].handle(), "modinv m");
            return make(vm, modinv(x, m));
        });

        // Primality. `isprime` is the deterministic naive O(sqrt n) trial division — exact, fast for
        // realistic inputs, and always terminates. For large n prefer the fast probabilistic
        // `isprobableprime`; use `isprimeaks` only when a deterministic polynomial-time witness is
        // specifically required (it is orders of magnitude slower).
        m.fn("isprime", {{"n"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "isprime");
            return vm.makeBool(isPrimeExact(coerce(vm, args[0].handle(), "isprime n")));
        });
        // `isprimeaks`: the deterministic polynomial-time AKS test. `maxdegree` bounds the AKS ring
        // degree r so an infeasibly-large n fails fast instead of OOMing (default is very high —
        // realistic inputs never reach it). AKS is exact but far slower than trial division and
        // Miller-Rabin, and is practical only for small n; prefer `isprime`/`isprobableprime` otherwise.
        m.fn("isprimeaks", {{"n"}, {"maxdegree", "Integer", vm.makeInt(static_cast<int64_t>(bigint::kAksDefaultMaxDegree))}},
             "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "isprimeaks");
            int64_t md = args[1].asInt("isprimeaks maxdegree");
            if (md < 2) throw KiritoError("isprimeaks: maxdegree must be >= 2");
            return vm.makeBool(isPrimeAKS(coerce(vm, args[0].handle(), "isprimeaks n"), static_cast<uint64_t>(md)));
        });
        m.fn("isprobableprime", {{"n"}, {"rounds", "Integer", vm.makeInt(40)}}, "Bool",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "isprobableprime");
            int64_t rounds = args[1].asInt("isprobableprime rounds");
            if (rounds < 1) throw KiritoError("isprobableprime: rounds must be >= 1");
            return vm.makeBool(isProbablePrime(coerce(vm, args[0].handle(), "isprobableprime n"),
                                               rounds));
        });
        m.fn("randomprime", {{"bits", "Integer"}, {"rounds", "Integer", vm.makeInt(25)}}, "BigInt",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "randomprime");
            int64_t bits = args[0].asInt("randomprime bits");
            int64_t rounds = args[1].asInt("randomprime rounds");
            if (bits < 2) throw KiritoError("randomprime: bits must be >= 2");
            if (bits > 1 << 16) throw KiritoError("randomprime: bits too large");
            if (rounds < 1) throw KiritoError("randomprime: rounds must be >= 1");
            return make(vm, randomPrime(static_cast<int>(bits), rounds));
        });

        m.value("zero", make(vm, Big{}));
        m.value("one", make(vm, fromInt64(1)));
    }
};

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif

}  // namespace kirito

#endif
