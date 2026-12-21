#ifndef KIRITO_DECIMAL_ROUND_HPP
#define KIRITO_DECIMAL_ROUND_HPP

// round(x, ndigits): the Float nearest to the EXACT decimal rounding, half away from zero, of the exact binary
// value of x. Computed on integers (the BigInt primitives), with no long double and no C math library, so the
// result is the same on every platform: scaling in floating point rounds before the rounding to digits does
// (2.675 * 100 is 267.49999999999997 exactly but 267.5 as a double), and powl / printf differ between C
// libraries in the last bit.
//
// Cost: x = m * 2^e with m < 2^53 and -1074 <= e <= 971. With ndigits = n >= 0 the work is a product m * 5^n
// and a correctly rounded division by 10^n, for n < -e <= 1074 only (from there on x is already a multiple of
// 10^-n); with n < 0 a division by 10^|n| (times 2^-e) and a product, for |n| < 309 only (from there on
// |x| < 10^|n| / 2 and the result is a zero). Operands stay below about 2^3600: O(L^2) limb operations, L <= 113.

#include <bit>
#include <cmath>
#include <cstdint>

#include "stdlib_int.hpp"

namespace kirito {

namespace decimalround {

// |x| = mantissa * 2^exponent for a finite, nonzero x; mantissa has at most 53 bits.
struct BinaryValue {
    uint64_t mantissa;
    int exponent;
};
inline BinaryValue binaryValue(double x) {
    const uint64_t bits = std::bit_cast<uint64_t>(x);
    const uint64_t fraction = bits & ((uint64_t(1) << 52) - 1);
    const int biased = static_cast<int>((bits >> 52) & 0x7ff);
    if (biased == 0) return {fraction, -1074};                            // subnormal
    return {fraction | (uint64_t(1) << 52), biased - 1075};
}

inline int64_t fractionBits(BinaryValue v) { return v.exponent < 0 ? -static_cast<int64_t>(v.exponent) : 0; }
inline bigint::Big tenTo(int64_t n) { return bigint::powU64(bigint::fromU64(10), static_cast<uint64_t>(n)); }
inline bigint::Big timesTwoTo(const bigint::Big& v, int64_t bits) {
    bigint::Big out{false, bigint::shiftedLeft(v.mag, static_cast<std::size_t>(bits))};
    out.trim();
    return out;
}
// a / b rounded half up (a >= 0, b > 0): floor((2a + b) / 2b).
inline bigint::Big quotientHalfUp(const bigint::Big& a, const bigint::Big& b) {
    return bigint::divmodFloor(bigint::add(timesTwoTo(a, 1), b), timesTwoTo(b, 1)).first;
}

// The Float nearest to |x| rounded half away from zero to n decimal places, for n < fractionBits(v).
inline double roundedMagnitude(BinaryValue v, int64_t n) {
    const bigint::Big m = bigint::fromU64(v.mantissa);
    if (n >= 0) {   // |x| * 10^n = m * 5^n / 2^(fractionBits - n), and the result is that, rounded, / 10^n
        const bigint::Big scaled = bigint::mul(m, bigint::powU64(bigint::fromU64(5), static_cast<uint64_t>(n)));
        const bigint::Big unit = timesTwoTo(bigint::fromU64(1), fractionBits(v) - n);
        return bigint::ratio(quotientHalfUp(scaled, unit), tenTo(n));
    }
    // |x| / 10^p, p = -n, is m * 2^exponent / 10^p; the result is that, rounded, * 10^p
    const int64_t p = -n;
    const bigint::Big numerator = v.exponent >= 0 ? timesTwoTo(m, v.exponent) : m;
    const bigint::Big denominator = timesTwoTo(tenTo(p), fractionBits(v));
    return bigint::toDouble(bigint::mul(quotientHalfUp(numerator, denominator), tenTo(p)));
}

// Past these no arithmetic is needed: from 1074 places on every Float is a multiple of 10^-n (fractionBits <=
// 1074), and from -309 places down every Float is below half of 10^|n| (the largest is about 1.8 * 10^308).
inline constexpr int64_t kPlacesKeepingEveryFloat = 1074;
inline constexpr int64_t kPlacesZeroingEveryFloat = -309;

}  // namespace decimalround

// x rounded half away from zero to n decimal places (n < 0 rounds to tens, hundreds, ...), as the Float nearest
// to the exact result; a result beyond the largest Float is infinity, a zero keeps the sign of x, and infinities
// and NaN pass through.
inline double roundToDecimalPlaces(double x, int64_t n) {
    if (!std::isfinite(x) || x == 0.0) return x;
    if (n >= decimalround::kPlacesKeepingEveryFloat) return x;
    if (n <= decimalround::kPlacesZeroingEveryFloat) return std::copysign(0.0, x);
    const decimalround::BinaryValue v = decimalround::binaryValue(x);
    if (n >= decimalround::fractionBits(v)) return x;   // x * 10^n is an integer already
    return std::copysign(decimalround::roundedMagnitude(v, n), x);
}

}  // namespace kirito

#endif
