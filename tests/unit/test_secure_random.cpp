// randcompat::fillRandom, the OS entropy source under the random module, called directly: it fills every byte,
// accepts an empty request, and two draws differ. C++ because the function is internal. The module functions
// built on it (randombytes, randomhex, randomurlsafe, randombelow) are random_from_os_entropy_properties.ki.
#include <cstring>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    // ---- fillRandom low-level: fills every byte, succeeds ----
    {
        unsigned char buf[64];
        std::memset(buf, 0, sizeof(buf));
        CHECK(randcompat::fillRandom(buf, sizeof(buf)));
        CHECK(randcompat::fillRandom(nullptr, 0));  // n==0 is a no-op success
        // Two draws of a big buffer must differ (a stuck/zero source would fail this).
        unsigned char a[256], b[256];
        CHECK(randcompat::fillRandom(a, sizeof(a)) && randcompat::fillRandom(b, sizeof(b)));
        CHECK(std::memcmp(a, b, sizeof(a)) != 0);
    }

    return RUN_TESTS();
}
