// embed_rules.cpp — a small forward-chaining rules engine. C++ owns the fact base (a working
// memory of Fact records) and the schedule; each RULE is a Kirito Dict:
//
//     {"name": String,
//      "match": Function(kb : Dict) -> List,     // list of "binding" dicts; empty = no match
//      "fire":  Function(kb : Dict, b : Dict) -> List}   // returns any NEW facts to assert
//
// The engine loops until nothing new was derived (fixpoint), then verifies the closure.
// Classic zoo example: from `has(x, "feathers")` conclude `is(x, "bird")`, from `is(x, "bird")`
// AND `has(x, "wings")` AND `swims(x)` conclude `is(x, "penguin")`, etc.

#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// A fact is a 3-tuple (predicate, arg1, arg2). arg2 is empty for unary preds like `is(x, y)`.
struct Fact {
    std::string pred, a, b;
    bool operator==(const Fact& o) const { return pred == o.pred && a == o.a && b == o.b; }
};

struct FactHash {
    std::size_t operator()(const Fact& f) const {
        auto h = std::hash<std::string>{};
        return h(f.pred) ^ (h(f.a) << 1) ^ (h(f.b) << 2);
    }
};

// Build the "kb" (knowledge base) Dict a Kirito rule sees: {pred: List of [a, b] pairs}.
// Returns the Dict wrapper, not d.handle(): the wrapper keeps the new Dict rooted for the caller.
static Dict buildKb(KiritoVM& vm, const std::vector<Fact>& facts) {
    // Bucket facts by predicate for fast Kirito-side iteration.
    std::unordered_map<std::string, std::vector<const Fact*>> byPred;
    for (const auto& f : facts) byPred[f.pred].push_back(&f);
    Dict d(vm);
    for (const auto& [pred, list] : byPred) {
        List row(vm);
        for (const Fact* f : list) {
            List pair(vm);
            pair.push(Value(vm, f->a));
            pair.push(Value(vm, f->b));
            row.push(pair);
        }
        d.set(pred, row);
    }
    return d;
}

// Iterate a Value known to be a List of Facts (each Fact is a 3-element list [pred, a, b])
// and append them to `facts` if not already present. Returns the number of NEW facts.
static int64_t assertNew(std::vector<Fact>& facts, std::unordered_set<Fact, FactHash>& seen,
                         Value returned) {
    int64_t added = 0;
    for (Value item : returned.items()) {
        auto parts = item.items();
        if (parts.size() < 2 || parts.size() > 3)
            throw KiritoError("rule fire must yield [pred, a] or [pred, a, b] triples");
        Fact f{parts[0].asStringRef("pred"), parts[1].asStringRef("a"),
               parts.size() == 3 ? parts[2].asStringRef("b") : std::string{}};
        if (seen.insert(f).second) {
            facts.push_back(f);
            ++added;
        }
    }
    return added;
}

// Drive rules to fixpoint. Returns the number of derivation rounds performed. The rules are Values (rooted),
// not Handles: a bare Handle in a std::vector is no GC root and every rule call allocates.
static int64_t runToFixpoint(KiritoVM& vm, const std::vector<Value>& rules, std::vector<Fact>& facts) {
    std::unordered_set<Fact, FactHash> seen(facts.begin(), facts.end());
    int64_t rounds = 0;
    while (true) {
        int64_t addedThisRound = 0;
        for (const Value& rule : rules) {
            // Rebuild the kb Dict BEFORE each rule so a rule fired earlier in the same round is
            // visible to a later rule (a forward-chainer that "iterates fastest wins" without
            // needing multiple fixpoint sweeps — classic RETE-lite).
            Value kb = buildKb(vm, facts);
            Value matchFn = rule.get("match");   // views: the rooted rule Dict holds both
            Value fireFn  = rule.get("fire");
            Value bindings = matchFn.call({kb});   // call roots its arguments and its result
            for (Value b : bindings.items())
                addedThisRound += assertNew(facts, seen, fireFn.call({kb, b}));
        }
        ++rounds;
        if (addedThisRound == 0) break;
        if (rounds > 100) throw KiritoError("rules: exceeded 100 rounds without fixpoint");
    }
    return rounds;
}

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    // runSource returns a fresh, unrooted Handle: adopt it so it survives the next allocation.
    auto compile = [&](const char* src) { return Value::adopting(vm, vm.runSource(src)); };

    // Rule 1: has(X, "feathers") -> is(X, "bird")
    Value r_bird = compile(R"KI(
var m = Function(kb) -> List:
    var out = []
    if "has" in kb:
        for pair in kb["has"]:
            if pair[1] == "feathers":
                out.append({"x": pair[0]})
    return out
var f = Function(kb, b) -> List:
    return [["is", b["x"], "bird"]]
{"name": "featherToBird", "match": m, "fire": f}
)KI");

    // Rule 2: is(X, "bird") AND swims(X) -> is(X, "penguin")
    Value r_penguin = compile(R"KI(
var m = Function(kb) -> List:
    var out = []
    if "is" not in kb:
        return out
    if "swims" not in kb:
        return out
    for iPair in kb["is"]:
        if iPair[1] == "bird":
            for sPair in kb["swims"]:
                if sPair[0] == iPair[0]:
                    out.append({"x": iPair[0]})
    return out
var f = Function(kb, b) -> List:
    return [["is", b["x"], "penguin"]]
{"name": "swimmingBird", "match": m, "fire": f}
)KI");

    // Rule 3: is(X, "bird") -> can(X, "fly") — but is(X, "penguin") -> NOT can(X, "fly")
    Value r_canFly = compile(R"KI(
var m = Function(kb) -> List:
    var out = []
    if "is" not in kb:
        return out
    var penguins = Set()
    for pair in kb["is"]:
        if pair[1] == "penguin":
            penguins.add(pair[0])
    for pair in kb["is"]:
        if pair[1] == "bird" and pair[0] not in penguins:
            out.append({"x": pair[0]})
    return out
var f = Function(kb, b) -> List:
    return [["can", b["x"], "fly"]]
{"name": "birdsCanFly", "match": m, "fire": f}
)KI");

    // Rule 4: is(X, "penguin") -> is(X, "waterfowl") (transitive classification)
    Value r_water = compile(R"KI(
var m = Function(kb) -> List:
    var out = []
    if "is" not in kb:
        return out
    for pair in kb["is"]:
        if pair[1] == "penguin":
            out.append({"x": pair[0]})
    return out
var f = Function(kb, b) -> List:
    return [["is", b["x"], "waterfowl"]]
{"name": "penguinIsWaterfowl", "match": m, "fire": f}
)KI");

    // Order matters: bird-classify first (so is-facts exist), then penguin-classify (so the
    // canFly rule can see the penguin and skip it), then canFly, then waterfowl.
    std::vector<Value> rules{r_bird, r_penguin, r_canFly, r_water};
    // Initial facts: pingu has feathers, wings, and swims; robin has feathers.
    std::vector<Fact> facts;
    facts.push_back({"has",   "pingu", "feathers"});
    facts.push_back({"has",   "pingu", "wings"});
    facts.push_back({"swims", "pingu", ""});
    facts.push_back({"has",   "robin", "feathers"});

    int64_t rounds = runToFixpoint(vm, rules, facts);
    // Round 1 derives all five facts (the kb is rebuilt before each rule, so later rules see earlier
    // derivations); round 2 derives nothing.
    CHECK(rounds == 2);
    CHECK(facts.size() == 9);

    auto hasFact = [&](Fact f) {
        for (const auto& x : facts) if (x == f) return true;
        return false;
    };
    CHECK(hasFact({"is", "pingu", "bird"}));
    CHECK(hasFact({"is", "pingu", "penguin"}));
    CHECK(hasFact({"is", "pingu", "waterfowl"}));
    CHECK(!hasFact({"can", "pingu", "fly"}));      // penguins do NOT fly
    CHECK(hasFact({"is", "robin", "bird"}));
    CHECK(hasFact({"can", "robin", "fly"}));       // robin is not a penguin -> can fly

    // ---- idempotence: running again on the closed set produces no new facts ----
    {
        auto before = facts.size();
        int64_t rounds2 = runToFixpoint(vm, rules, facts);
        CHECK(facts.size() == before);
        CHECK(rounds2 == 1);
    }

    // ---- adversarial: a rule whose `fire` returns a badly-shaped triple throws ----
    {
        Value badFire = compile(R"KI(
var m = Function(kb) -> List: return [{"x": "n/a"}]
var f = Function(kb, b) -> List: return [["only-one-arg"]]
{"match": m, "fire": f}
)KI");
        std::vector<Value> r2{badFire};
        std::vector<Fact> f2;
        CHECK_THROWS_MSG(runToFixpoint(vm, r2, f2), "rule fire must yield [pred, a] or [pred, a, b] triples");
        CHECK(f2.empty());
    }

    // ---- infinite-rule detection: a rule that always finds a new binding is capped at 100
    //      rounds so a bad ruleset can't hang the engine ----
    {
        Value inf = compile(R"KI(
var counter = [0]
var m = Function(kb) -> List: return [{"n": counter[0]}]
var f = Function(kb, b):
    counter[0] = counter[0] + 1
    return [["counted", String(counter[0] - 1), ""]]
{"match": m, "fire": f}
)KI");
        std::vector<Value> rInf{inf};
        std::vector<Fact> fInf;
        CHECK_THROWS_MSG(runToFixpoint(vm, rInf, fInf), "rules: exceeded 100 rounds without fixpoint");
        CHECK(fInf.size() == 101);   // one new fact per round; the 101st round trips the cap
        CHECK(fInf.back() == (Fact{"counted", "100", ""}));
    }

    // ---- edge: no facts at all — no rule matches, the fixpoint is reached in one round ----
    {
        std::vector<Fact> none;
        CHECK(runToFixpoint(vm, rules, none) == 1);
        CHECK(none.empty());
    }

    return RUN_TESTS();
}
