#ifndef KIRITO_WIDE_INT_HPP
#define KIRITO_WIDE_INT_HPP

// 64-bit modular multiplication with an exact 128-bit intermediate. Compilers offer a 128-bit integer only
// on 64-bit targets, so a portable version exists beside the native one; the two must agree on every input
// (tests/unit/test_wide_int.cpp compares them wherever both are available).

#include <bit>
#include <cstdint>

namespace kirito::wide {

struct U128 {
    std::uint64_t hi, lo;
};

// The full 128-bit product, from four 32x32-bit partial products.
constexpr U128 mulWide(std::uint64_t a, std::uint64_t b) {
    constexpr std::uint64_t low = 0xffffffffu;
    const std::uint64_t a0 = a & low, a1 = a >> 32, b0 = b & low, b1 = b >> 32;
    const std::uint64_t p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
    const std::uint64_t mid = (p00 >> 32) + (p01 & low) + (p10 & low);   // at most 3 * (2^32 - 1): no overflow
    return {p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32), (mid << 32) | (p00 & low)};
}

// n mod d, for n.hi < d (so the quotient fits 64 bits). Knuth's Algorithm D with two base-2^32 quotient
// digits: normalize so the divisor's top bit is set, estimate each digit from the top halves, then correct
// the estimate, which is at most two too large.
constexpr std::uint64_t remWide(U128 n, std::uint64_t d) {
    constexpr std::uint64_t low = 0xffffffffu;
    const int shift = std::countl_zero(d);
    d <<= shift;
    const std::uint64_t d1 = d >> 32, d0 = d & low;
    const std::uint64_t high = shift ? (n.hi << shift) | (n.lo >> (64 - shift)) : n.hi;
    const std::uint64_t rest = n.lo << shift;
    auto reduce = [&](std::uint64_t top, std::uint64_t digit) {   // (top * 2^32 + digit) mod d, for top < d
        std::uint64_t q = top / d1, r = top % d1;
        while ((q >> 32) != 0 || q * d0 > ((r << 32) | digit)) {
            --q;
            r += d1;
            if ((r >> 32) != 0) break;   // the comparison can no longer hold
        }
        return ((top << 32) | digit) - q * d;   // exact mod 2^64: the true remainder is below d
    };
    return reduce(reduce(high, rest >> 32), rest & low) >> shift;
}

constexpr std::uint64_t mulModPortable(std::uint64_t a, std::uint64_t b, std::uint64_t m) {
    return remWide(mulWide(a % m, b % m), m);   // both factors below m, so the product's high word is too
}

// a * b mod m, exactly. Precondition: m != 0.
#ifdef __SIZEOF_INT128__
__extension__ typedef unsigned __int128 NativeU128;
constexpr std::uint64_t mulMod(std::uint64_t a, std::uint64_t b, std::uint64_t m) {
    return static_cast<std::uint64_t>(static_cast<NativeU128>(a) * b % m);
}
#else
constexpr std::uint64_t mulMod(std::uint64_t a, std::uint64_t b, std::uint64_t m) {
    return mulModPortable(a, b, m);
}
#endif

}  // namespace kirito::wide

#endif
