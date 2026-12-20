// wide_int.hpp and the fixed hash algorithms. C++ because both are internal: a 64-bit build never runs the
// portable multiplication from Kirito, and neither std::hash nor __int128 is visible there.
#include <cstdint>
#include <functional>
#include <random>
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    [[maybe_unused]] const std::uint64_t edges[] = {0, 1, 2, 3, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0x100000000u, 0x100000001u,
                                   0xfffffffe00000001u, 0x7fffffffffffffffu, 0x8000000000000000u,
                                   0x8000000000000001u, 0xffffffff00000000u, ~0ull - 1, ~0ull};

    // Vectors computed independently with Python, so a 32-bit build has an oracle too.
    CHECK(wide::mulModPortable(~0ull, ~0ull, ~0ull - 1) == 1);
    CHECK(wide::mulModPortable(0x7fffffffffffffffu, 0x7ffffffffffffffeu, 0x8000000000000001u) == 6);
    CHECK(wide::mulModPortable(123456789012345678u, 987654321098765432u, 1000000007u) == 854595951u);
    CHECK(wide::mulModPortable(5, 7, 1) == 0);

    // (a * b) mod m satisfies identities that need no wider type.
    std::mt19937_64 rng(20261220);
    auto sized = [&] { return rng() >> (rng() & 63); };   // every magnitude, not just near 2^64
    int broken = 0;
    for (int i = 0; i < 200000; ++i) {
        const std::uint64_t a = sized(), b = sized(), m = sized() | 1;
        const std::uint64_t product = wide::mulModPortable(a, b, m);
        if (product >= m || product != wide::mulModPortable(b, a, m)) ++broken;
        // a*b + a == a*(b+1), mod m
        const std::uint64_t next = wide::mulModPortable(a, (b % m + 1) % m, m), r = a % m;
        if (next != (product >= m - r ? product - (m - r) : product + r)) ++broken;
    }
    CHECK(broken == 0);

#ifdef __SIZEOF_INT128__
    auto agrees = [](std::uint64_t a, std::uint64_t b, std::uint64_t m) {
        return wide::mulModPortable(a, b, m) == wide::mulMod(a, b, m);
    };
    int mismatches = 0;
    for (std::uint64_t a : edges) for (std::uint64_t b : edges) for (std::uint64_t m : edges)
        if (m != 0 && !agrees(a, b, m)) ++mismatches;
    for (int i = 0; i < 1000000; ++i) {
        const std::uint64_t m = sized();
        if (m != 0 && !agrees(sized(), sized(), m)) ++mismatches;
    }
    CHECK(mismatches == 0);
#endif

#if defined(__GLIBCXX__) && defined(__LP64__)
    // Kirito's fixed hash IS what 64-bit libstdc++ computes, which is what hash.hash() returned before it
    // was fixed: existing values must not change.
    for (std::size_t n = 0; n < 70; ++n) {
        std::string s;
        for (std::size_t i = 0; i < n; ++i) s.push_back(static_cast<char>(rng()));
        CHECK(hashmix::hashBytes(s.data(), s.size()) == std::hash<std::string>{}(s));
    }
    for (double d : {0.0, -0.0, 0.1, -1.5, 1e300, 5e-324}) CHECK(hashmix::hashDouble(d) == std::hash<double>{}(d));
#endif

    // A saturating size never turns a huge request into a small one.
    CHECK(toSize(std::int64_t{7}) == 7);
    CHECK(toSize(std::int64_t{0x100000001}) >= 0xffffffffu);
    CHECK(toSize(INT64_MAX) >= 0xffffffffu);

    // Dict keys that differ only above bit 32 must not share a bucket: a hash narrowed to 32 bits puts them
    // all in one, and every insert then scans the rest.
    {
        fum::unordered_set<std::size_t> buckets;
        for (std::int64_t i = 0; i < 4096; ++i) buckets.insert(hashmix::seededMix(1, hashmix::hashInt(i << 32)));
        CHECK(buckets.size() > 4000);
        fum::unordered_set<std::size_t> handles;
        for (std::uint32_t g = 1; g <= 4096; ++g) handles.insert(std::hash<Handle>{}(Handle{5, g}));
        CHECK(handles.size() > 4000);
    }
    return RUN_TESTS();
}
