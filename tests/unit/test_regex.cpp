// A property-based fuzz on the internal regex engine (reng:: compile/run/toCodepoints, the raw slot array of
// a MatchResult), which Kirito cannot reach: the regex module shows only compile/search/match/... results. The
// module's behaviour is tests/scripts/unit_regex.ki, and its linear-time stress is
// regex_linear_time_and_escape_range.ki.
#include <random>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"
#include "kirito/regex_engine.hpp"

using namespace kirito;

int main() {
    // -------------------------------------------------- property-based fuzz on the engine
    {
        using namespace reng;
        std::mt19937 rng(0x9E3779B9u);
        const char* atoms[] = {"a", "b", "c", ".", "\\d", "\\w", "[ab]", "[^a]", "(a|b)", "x"};
        const char* quants[] = {"", "*", "+", "?", "*?", "+?", "{1,3}", "{2}"};
        for (int iter = 0; iter < 3000; ++iter) {
            // build a small random pattern
            std::string pat;
            int parts = 1 + (rng() % 4);
            for (int i = 0; i < parts; ++i) {
                pat += atoms[rng() % 10];
                pat += quants[rng() % 8];
                if (i + 1 < parts && (rng() % 4 == 0)) pat += "|";
            }
            Program prog;
            try { prog = compile(pat, (rng() % 2) ? IGNORECASE : 0); }
            catch (const RegexError&) { continue; }   // some random patterns are invalid; skip
            // random input over a small alphabet
            std::string in;
            int len = static_cast<int>(rng() % 12);
            for (int i = 0; i < len; ++i) in += static_cast<char>('a' + (rng() % 4));
            auto text = toCodepoints(in);
            MatchResult r = run(prog, text, 0, false, false);   // must terminate (linear time)
            if (r.matched) {
                // invariants: whole-match span is well-formed and within bounds
                int a = r.slots[0], b = r.slots[1];
                CHECK(a >= 0 && a <= b && b <= static_cast<int>(text.size()));
                // every participating group lies within the whole match
                for (int g = 1; g <= prog.numGroups; ++g) {
                    int ga = r.slots[2 * g], gb = r.slots[2 * g + 1];
                    if (ga >= 0) CHECK(ga >= a && ga <= gb && gb <= b);
                }
                // the matched substring, fullmatched against the same pattern, still matches
                std::vector<int32_t> sub(text.begin() + a, text.begin() + b);
                CHECK(run(prog, sub, 0, true, true).matched);
            }
        }
    }

    return RUN_TESTS();
}
