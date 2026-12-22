// embed_dice.cpp — a deterministic tabletop combat resolver. C++ owns the two combatants (hp as
// int) and the round loop; Kirito owns the DICE POLICY: a seeded RNG plus an attack-resolution
// Function(attacker: Dict, defender: Dict, rng) -> Dict that rolls dice and returns
// {"hit": Bool, "damage": Integer}. Because the RNG is seeded (Random(42)) the whole fight is
// reproducible, so C++ asserts the outcome's INVARIANTS (loser at 0 hp, winner alive, hp never
// negative, round count consistent) and that a fresh identically-seeded run replays bit-for-bit.
//
// Flow per round: C++ (pick attacker/defender) → Kirito (roll to hit + damage, advancing the
// persistent rng) → C++ (apply clamped damage, swap sides).

#include <algorithm>
#include <array>
#include <string>
#include <utility>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

struct Combatant {
    std::string name;
    int64_t     hp;
    int64_t     attack;
    int64_t     defense;
    int64_t     power;   // max damage die
};

// Hand a combatant to Kirito as a Dict the resolver can read. Returns the Dict wrapper, which roots
// the new Dict (its bare handle would be unrooted the moment the wrapper died).
static Dict combatantToDict(KiritoVM& vm, const Combatant& c) {
    Dict d(vm);
    d.set("name",    Value(vm, c.name));
    d.set("hp",      Value(vm, c.hp));
    d.set("attack",  Value(vm, c.attack));
    d.set("defense", Value(vm, c.defense));
    d.set("power",   Value(vm, c.power));
    return d;
}

// The arena keeps the resolver and the persistent rng across every round of every fight, so it PINS
// them: a bare Handle member is not a GC root.
class DiceArena {
public:
    DiceArena(KiritoVM& vm, Handle resolver, Handle rng)
        : vm_(vm), resolver_(vm, resolver), rng_(vm, rng) {}

    struct Outcome {
        std::string winner;
        int64_t     winnerHp = 0;
        int64_t     loserHp  = 0;
        int         rounds    = 0;
        int64_t     minHp     = 0;   // lowest hp observed anywhere in the fight
        bool        ended     = false;
    };

    // Run the fight to the death. `a` strikes first each of its turns.
    Outcome fight(Combatant a, Combatant b, int maxRounds) {
        Combatant* atk = &a;
        Combatant* def = &b;
        Outcome out;
        out.minHp = std::min(a.hp, b.hp);

        while (a.hp > 0 && b.hp > 0 && out.rounds < maxRounds) {
            ++out.rounds;
            auto [hit, dmg] = resolve(*atk, *def);
            if (hit && dmg > 0) {
                def->hp -= dmg;
                if (def->hp < 0) def->hp = 0;   // hp floors at zero, never negative
            }
            out.minHp = std::min(out.minHp, std::min(a.hp, b.hp));
            std::swap(atk, def);
        }

        if (a.hp <= 0 || b.hp <= 0) {
            out.ended = true;
            const Combatant& winner = (a.hp > 0) ? a : b;
            const Combatant& loser  = (a.hp > 0) ? b : a;
            out.winner   = winner.name;
            out.winnerHp = winner.hp;
            out.loserHp  = loser.hp;
        }
        return out;
    }

private:
    // Call the Kirito resolver; validate the returned Dict shape strictly.
    std::pair<bool, int64_t> resolve(const Combatant& atk, const Combatant& def) {
        Dict a = combatantToDict(vm_, atk);
        Dict d = combatantToDict(vm_, def);
        std::array<Handle, 3> args{a, d, rng_};
        // A raw call returns a fresh, unrooted handle: adopt (pin) it before anything allocates.
        Value r = Value::adopting(vm_, vm_.arena().deref(resolver_).call(vm_, args));

        if (!r.isDict())
            throw KiritoError("resolver must return a Dict, got '" + r.typeName() + "'");
        Dict rd = r.asDict("resolver result");
        if (!rd.has("hit") || !rd.has("damage"))
            throw KiritoError("resolver Dict must carry both 'hit' and 'damage'");

        bool    hit = r.get("hit").asBool("hit");
        int64_t dmg = r.get("damage").asInt("damage");
        return {hit, dmg};
    }

    KiritoVM&    vm_;
    PinnedHandle resolver_;
    PinnedHandle rng_;
};

// A freshly-seeded rng: the trailing `rng` expression is what runSource returns (a fresh, unrooted
// handle, so it is adopted at once).
static Value freshRng(KiritoVM& vm) {
    return Value::adopting(vm, vm.runSource("var random = import(\"random\")\nvar rng = random.Random(42)\nrng\n"));
}

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    // runSource hands back a fresh, unrooted handle; adopt it so the next runSource cannot collect it.
    auto compile = [&](const char* src) { return Value::adopting(vm, vm.runSource(src)); };

    // The real dice policy: d20-to-hit against defense, then a power-sided damage die.
    Value resolver = compile(R"KI(
Function(attacker: Dict, defender: Dict, rng) -> Dict:
    var roll = rng.randint(1, 20)
    var hit = (roll + attacker["attack"]) >= defender["defense"]
    var dmg = 0
    if hit:
        dmg = rng.randint(1, attacker["power"])
    return {"hit": hit, "damage": dmg}
)KI");

    const Combatant knight{"Knight", 30, 6, 13, 6};
    const Combatant goblin{"Goblin", 24, 4, 11, 5};

    Value rngH = freshRng(vm);

    DiceArena arena(vm, resolver, rngH);
    auto first = arena.fight(knight, goblin, 1000);

    // ---- outcome invariants (true regardless of the exact rolls) ----
    CHECK(first.ended);                 // the fight resolves within the round cap
    CHECK(first.rounds > 0);
    CHECK(first.loserHp == 0);          // the loser is dropped to exactly zero
    CHECK(first.winnerHp > 0);          // the winner is still standing
    CHECK(first.winnerHp <= 30);        // nobody gains hp
    CHECK(first.minHp >= 0);            // hp is never negative at any point
    CHECK(!first.winner.empty());
    CHECK(first.winner == "Knight" || first.winner == "Goblin");

    // ---- determinism: a fresh Random(42) replays the same fight byte-for-byte ----
    {
        Value rng2 = freshRng(vm);
        DiceArena arena2(vm, resolver, rng2);
        auto replay = arena2.fight(knight, goblin, 1000);
        CHECK(replay.winner   == first.winner);
        CHECK(replay.winnerHp == first.winnerHp);
        CHECK(replay.loserHp  == first.loserHp);
        CHECK(replay.rounds   == first.rounds);
    }

    // ---- the persistent rng ADVANCES: continuing the same rng into a rematch diverges from a
    //      fresh-seeded fight (proof the handle carries state across calls) ----
    {
        auto rematch = arena.fight(knight, goblin, 1000);   // same arena → same, now-advanced rng
        CHECK(rematch.ended);
        // At least one of the recorded facts differs from the first fresh-seeded fight.
        bool diverged = rematch.winner != first.winner
                     || rematch.winnerHp != first.winnerHp
                     || rematch.rounds != first.rounds;
        CHECK(diverged);
    }

    // ---- adversarial: resolver returns a Dict missing "damage" → strict validation throws ----
    {
        Value bad = compile(R"KI(
Function(attacker: Dict, defender: Dict, rng) -> Dict:
    return {"hit": True}
)KI");
        DiceArena badArena(vm, bad, freshRng(vm));
        CHECK_THROWS_MSG(badArena.fight(knight, goblin, 1000), "resolver Dict must carry both 'hit' and 'damage'");
    }

    // ---- adversarial: resolver returns a non-Dict entirely → throws ----
    {
        Value wrong = compile(R"KI(
Function(attacker: Dict, defender: Dict, rng):
    return rng.randint(1, 6)
)KI");
        DiceArena wrongArena(vm, wrong, freshRng(vm));
        CHECK_THROWS_MSG(wrongArena.fight(knight, goblin, 1000), "resolver must return a Dict, got 'Integer'");
    }

    // ---- adversarial: resolver returns the right keys with the wrong kind → the typed read throws ----
    {
        Value mistyped = compile(R"KI(
Function(attacker: Dict, defender: Dict, rng) -> Dict:
    return {"hit": 1, "damage": 2}
)KI");
        DiceArena mistypedArena(vm, mistyped, freshRng(vm));
        CHECK_THROWS_MSG(mistypedArena.fight(knight, goblin, 1000), "hit expected Bool, got 'Integer'");
    }

    return RUN_TESTS();
}
