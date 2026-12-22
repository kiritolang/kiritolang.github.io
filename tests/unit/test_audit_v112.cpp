// Regression tests for the v1.12 hardening pass (.audit/v1.12/FINDINGS.md) that only C++ can reach: the live
// count after the adaptive GC threshold ran (no program can read liveCount), and net::redirectScope, the pure
// policy of which headers a redirect keeps (a program sees it only through a real cross-origin redirect). The
// findings a program can reach are tests/scripts/audit_v112_regressions.ki, gc_fresh_elements_survive_callbacks_soak.ki
// and error_locations_in_fstrings_and_conditions.ki.
#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    // === M1 (perf): the DEFAULT (adaptive) GC threshold still reclaims. 300k short-lived allocations
    // with no explicit setGcThreshold must keep the live set small (collections run + retarget). ===
    {
        KiritoVM vm;
        vm.runSource("var i = 0\nwhile i < 300000:\n  var t = [i, i + 1]\n  i = i + 1\n");
        CHECK(vm.liveCount() < 100000);
    }
    // === NET-1 (security): a redirect must not forward the Authorization header / cookie jar to a
    // different origin or over an https->http downgrade. The policy is pure, so test it directly. ===
    {
        auto scope = [](const char* from, const char* to) {
            return net::redirectScope(net::parseUrl(from), net::parseUrl(to));
        };
        // same origin -> keep both
        auto s1 = scope("https://api.example.com/a", "https://api.example.com/b");
        CHECK(!s1.dropAuth); CHECK(!s1.dropCookies);
        // different host -> drop both
        auto s2 = scope("https://api.example.com/a", "https://evil.example.net/b");
        CHECK(s2.dropAuth); CHECK(s2.dropCookies);
        // different port, same host -> drop auth (cookies are host-scoped, not port-scoped -> kept)
        auto s3 = scope("http://127.0.0.1:8080/a", "http://127.0.0.1:9090/b");
        CHECK(s3.dropAuth); CHECK(!s3.dropCookies);
        // https -> http downgrade, same host -> drop auth (cookies same-host kept)
        auto s4 = scope("https://api.example.com/a", "http://api.example.com/b");
        CHECK(s4.dropAuth); CHECK(!s4.dropCookies);
        // http -> https upgrade, same host -> keep both (as requests does)
        auto s5 = scope("http://api.example.com/a", "https://api.example.com/b");
        CHECK(!s5.dropAuth); CHECK(!s5.dropCookies);
        // host names compare without case -> same origin, keep both
        auto s6 = scope("https://API.Example.com/a", "https://api.example.COM/b");
        CHECK(!s6.dropAuth); CHECK(!s6.dropCookies);
        // an explicit default port is the default port -> keep both
        auto s7 = scope("http://api.example.com:80/a", "http://api.example.com/b");
        CHECK(!s7.dropAuth); CHECK(!s7.dropCookies);
        // an upgrade keeps the credentials only between the standard ports
        auto s8 = scope("http://api.example.com:8080/a", "https://api.example.com/b");
        CHECK(s8.dropAuth); CHECK(!s8.dropCookies);
        auto s9 = scope("http://api.example.com/a", "https://api.example.com:8443/b");
        CHECK(s9.dropAuth); CHECK(!s9.dropCookies);
        // a different host that only shares a suffix is another host
        auto s10 = scope("https://example.com/a", "https://notexample.com/b");
        CHECK(s10.dropAuth); CHECK(s10.dropCookies);
    }

    return RUN_TESTS();
}
