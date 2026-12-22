// embed_markov_text.cpp — a bigram Markov text model. C++ owns the training/generation control
// loop and the fixed RNG seed; Kirito owns the two policies (compiled from source):
//   build   : Function(corpus: String) -> Dict        — split the corpus, map each word to the
//                                                        ordered List of words that follow it.
//   generate: Function(model: Dict, start, n, rng) -> List of String
//                                                        — walk the chain, picking each next word
//                                                        with a SEEDED Random(7) so the output is
//                                                        deterministic.
//
// Flow: C++ (feed corpus) -> Kirito build -> C++ holds the model Dict -> Kirito generate (seeded)
// -> C++ verifies structural invariants (starts with `start`; every step is a legal edge).

#include <cstdint>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// The corpus splitting lives INSIDE Kirito (.split()), and so does the whole bigram walk. C++ never
// tokenizes — it only drives and audits.
static const char* BUILD_SRC = R"KI(
Function(corpus : String) -> Dict:
    var words = corpus.split()
    var model = {}
    var i = 0
    while i < len(words) - 1:
        var w = words[i]
        var nxt = words[i + 1]
        if not (w in model):
            model[w] = []
        model[w].append(nxt)
        i = i + 1
    return model
)KI";

static const char* GEN_SRC = R"KI(
Function(model : Dict, start : String, n : Integer, rng) -> List:
    if not (start in model):
        throw "start word not in model: " + start
    var result = [start]
    var current = start
    while len(result) < n:
        var choices = model[current]
        if len(choices) == 0:
            break
        var nxt = rng.choice(choices)
        result.append(nxt)
        current = nxt
    return result
)KI";

class MarkovEngine {
public:
    // The policies are kept across every later call, so they are pinned, not held as bare Handles.
    MarkovEngine(KiritoVM& vm, Handle build, Handle gen) : build_(vm, build), gen_(vm, gen) {}

    // corpus -> model Dict. call() roots its arguments while it runs and returns a rooted Value.
    Value train(const std::string& corpus) const { return build_.value().call({corpus}); }

    // (model, start, n, rng) -> List of String. rng is passed straight through, so a fixed Random(7) makes the
    // walk deterministic. model and rng must be rooted by the caller (they are Values there).
    Value generate(const Value& model, const std::string& start, int64_t n, const Value& rng) const {
        return gen_.value().call({model, start, n, rng});
    }

private:
    PinnedHandle build_;
    PinnedHandle gen_;
};

// What a call threw: a KiritoError's message, or the String form of a value a Kirito `throw` raised (KiritoThrow's
// what() is the fixed label "Kirito value thrown", so CHECK_THROWS_MSG can't see the payload).
template <class F>
static std::string thrownPayload(KiritoVM& vm, F&& f) {
    try {
        f();
    } catch (const KiritoError& e) {
        return std::string("KiritoError: ") + e.what();
    } catch (const KiritoThrow& t) {
        PinnedHandle payload(vm, t.value);
        return payload.value().str();
    }
    return "<no throw>";
}

// The follow-words of `word` as a plain vector<string> (empty if the word is a dead end / absent).
static std::vector<std::string> follows(Value model, const std::string& word) {
    std::vector<std::string> out;
    Dict m = model.asDict("model");
    if (auto lst = m.tryGet(word))
        for (Value w : lst->items())
            out.push_back(w.asStringRef("follow word"));
    return out;
}

// Is word -> next a legal transition in the model?
static bool legalEdge(Value model, const std::string& from, const std::string& to) {
    for (const std::string& w : follows(model, from))
        if (w == to) return true;
    return false;
}

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    // runSource returns a fresh handle nothing else holds: adopt it, so it lives as long as the Value does.
    Value build = Value::adopting(vm, vm.runSource(BUILD_SRC));
    Value gen   = Value::adopting(vm, vm.runSource(GEN_SRC));
    MarkovEngine engine(vm, build, gen);

    // A fresh, seeded RNG. A brand-new Random(7) each time it is used gives a reproducible stream.
    auto freshRng = [&]() {
        return Value::adopting(vm, vm.runSource("var random = import(\"random\")\nrandom.Random(7)"));
    };

    // ---- train ----
    // Bigrams of "the cat sat on the mat the cat ran":
    //   the->cat  cat->sat  sat->on  on->the  the->mat  mat->the  the->cat  cat->ran
    const std::string corpus = "the cat sat on the mat the cat ran";
    Value model = engine.train(corpus);

    // ---- structural checks on the learned transitions ----
    CHECK(model.isDict());
    {
        std::vector<std::string> theFollows = follows(model, "the");
        // "the" is followed (in order) by cat, mat, cat.
        CHECK(theFollows.size() == 3);
        int cat = 0, mat = 0;
        for (const std::string& w : theFollows) {
            if (w == "cat") ++cat;
            if (w == "mat") ++mat;
        }
        CHECK(cat == 2);
        CHECK(mat == 1);
        CHECK(legalEdge(model, "the", "cat"));
        CHECK(legalEdge(model, "the", "mat"));
        CHECK(!legalEdge(model, "the", "on"));
    }
    // A few more edges the builder must have captured.
    CHECK(legalEdge(model, "cat", "sat"));
    CHECK(legalEdge(model, "cat", "ran"));
    CHECK(legalEdge(model, "sat", "on"));
    CHECK(legalEdge(model, "on", "the"));
    CHECK(legalEdge(model, "mat", "the"));
    // "ran" is a terminal word (never appears before another) — a dead end, not a key.
    CHECK(follows(model, "ran").empty());

    // ---- generate: seeded, so deterministic; assert INVARIANTS, not exact text ----
    {
        Value seq = engine.generate(model, "the", 6, freshRng());
        CHECK(seq.isList());
        std::vector<std::string> words;
        for (Value w : seq.items()) words.push_back(w.asStringRef("generated word"));

        CHECK(!words.empty());
        CHECK(words.size() <= 6);        // "up to n" words
        CHECK(words.front() == "the");   // starts with `start`
        // every consecutive pair is a legal edge in the model (unless we hit a dead end and stopped)
        for (std::size_t i = 0; i + 1 < words.size(); ++i)
            CHECK(legalEdge(model, words[i], words[i + 1]));
    }

    // ---- determinism: two independent Random(7) walks produce the SAME sequence ----
    {
        Value a = engine.generate(model, "the", 5, freshRng());
        Value b = engine.generate(model, "the", 5, freshRng());
        CHECK(a.len() == b.len());
        std::vector<Value> av = a.items(), bv = b.items();
        for (std::size_t i = 0; i < av.size(); ++i)
            CHECK(av[i].asStringRef("a") == bv[i].asStringRef("b"));
    }

    // ---- n == 1 yields exactly the start word (no transition taken) ----
    {
        Value one = engine.generate(model, "cat", 1, freshRng());
        CHECK(one.isList());
        CHECK(one.len() == 1);
        CHECK(one.items().at(0).asStringRef("only word") == "cat");
    }

    // ---- adversarial: a start word with no model entry must throw. Note this includes a *terminal*
    //      corpus word like "ran" (it never precedes another, so the builder makes no key for it) —
    //      indistinguishable here from a word that never appeared at all. ----
    CHECK(thrownPayload(vm, [&] { engine.generate(model, "ran", 5, freshRng()); })
          == "start word not in model: ran");                                       // terminal word: no key
    CHECK(thrownPayload(vm, [&] { engine.generate(model, "zzz-not-a-word", 5, freshRng()); })
          == "start word not in model: zzz-not-a-word");                            // never in the corpus

    // ---- edge: an empty corpus has no bigrams, so the model is an empty Dict ----
    {
        Value empty = engine.train("");
        CHECK(empty.isDict());
        CHECK(empty.len() == 0);
        CHECK(thrownPayload(vm, [&] { engine.generate(empty, "the", 3, freshRng()); })
              == "start word not in model: the");
    }

    // ---- adversarial: the policy's declared parameter types are enforced at the call boundary ----
    {
        List notAModel(vm, {"the", "cat"});
        CHECK_THROWS_MSG(engine.generate(notAModel, "the", 3, freshRng()), "argument 'model' must be Dict, got List");
    }

    return RUN_TESTS();
}
