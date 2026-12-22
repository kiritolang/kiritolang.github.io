// randcompat::fillRandom, the OS entropy source under the random module, called directly: it fills every byte,
// accepts an empty request, and two draws differ. C++ because the function is internal. The module functions
// built on it (randombytes, randomhex, randomurlsafe, randombelow) are random_from_os_entropy_properties.ki.
#include <cstring>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    // ---- fillRandom low-level: fills every byte, succeeds ----
    {
        unsigned char buf[64];
        std::memset(buf, 0, sizeof(buf));
        CHECK(randcompat::fillRandom(buf, sizeof(buf)));
        // every byte was written: a zeroed buffer keeps about one zero in 256 bytes, so 64 random bytes hold more
        // than 8 zeros with a probability below 1e-12, and an unwritten tail would be all zeros
        int zeros = 0;
        for (unsigned char c : buf) zeros += c == 0;
        CHECK(zeros < 8);
        CHECK(buf[60] | buf[61] | buf[62] | buf[63]);
        // a request larger than one read of the OS source (getrandom gives at most 256 bytes per call on some
        // systems; BCryptGenRandom has no such limit) is filled whole
        std::vector<unsigned char> large(1 << 20, 0);
        CHECK(randcompat::fillRandom(large.data(), large.size()));
        std::size_t largeZeros = 0;
        for (unsigned char c : large) largeZeros += c == 0;
        CHECK(largeZeros < 4096 + 1024 && largeZeros > 4096 - 1024);   // 1 MiB / 256 = 4096, sd 64
        CHECK(randcompat::fillRandom(nullptr, 0));  // n==0 is a no-op success
        // Two draws of a big buffer must differ (a stuck/zero source would fail this).
        unsigned char a[256], b[256];
        CHECK(randcompat::fillRandom(a, sizeof(a)) && randcompat::fillRandom(b, sizeof(b)));
        CHECK(std::memcmp(a, b, sizeof(a)) != 0);
    }

    return RUN_TESTS();
}
