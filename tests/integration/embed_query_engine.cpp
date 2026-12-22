// embed_query_engine.cpp — an in-memory query engine over a table of row Dicts. C++ owns the table
// (a vector<PinnedHandle> of GC-rooted row Dicts) and the filter→project→reduce control loop; Kirito owns
// the query LOGIC: a WHERE predicate Function(row: Dict) -> Bool, a projection
// Function(row: Dict) -> Dict, and an aggregation reducer Function(acc, row: Dict) -> <acc> with a
// C++-supplied seed.
//
// Flow per query: C++ (iterate table) → Kirito (predicate) → C++ (keep/drop) → Kirito (projection or
// reducer) → C++ (collect / accumulate result).

#include <cstdint>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// A person row in the source domain. C++ builds each into a Kirito Dict the queries operate on.
struct Person {
    std::string name;
    int64_t     age;
    std::string dept;
};

class QueryEngine {
public:
    explicit QueryEngine(KiritoVM& vm) : vm_(vm) {}

    // Build a row Dict and pin it for the engine's lifetime: the table outlives any single query call,
    // and a bare Handle member is not a GC root (nor can a RootScope be a member).
    void load(const Person& p) {
        Dict d(vm_);
        d.set("name", Value(vm_, p.name));
        d.set("age",  Value(vm_, p.age));
        d.set("dept", Value(vm_, p.dept));
        rows_.emplace_back(d);
    }

    std::size_t size() const { return rows_.size(); }

    // WHERE: run the predicate over every row, return the rows for which it is truthy. A predicate
    // that returns a non-Bool is a programming error in the query — reject it loudly.
    // Value::call roots its arguments and its result, so no raw Handle is held across an allocation.
    std::vector<Value> filter(const Value& predicate) const {
        std::vector<Value> kept;
        for (const PinnedHandle& row : rows_) {
            Value verdict = predicate.call({row.value()});
            if (!verdict.isBool())
                throw KiritoError("query: WHERE predicate must return a Bool, got '" +
                                  verdict.typeName() + "'");
            if (verdict.asBool("predicate"))
                kept.push_back(row.value());
        }
        return kept;
    }

    // PROJECT: map each row through a projection returning a new Dict (a subset/rename of columns).
    std::vector<Value> project(const std::vector<Value>& rowsIn, const Value& projection) const {
        std::vector<Value> out;
        for (const Value& row : rowsIn) {
            Value projected = projection.call({row});
            if (!projected.isDict())
                throw KiritoError("query: projection must return a Dict, got '" +
                                  projected.typeName() + "'");
            out.push_back(projected);
        }
        return out;
    }

    // REDUCE: fold the rows with Function(acc, row) -> acc, threading the accumulator from `seed`.
    Value reduce(const std::vector<Value>& rowsIn, Value seed, const Value& reducer) const {
        Value acc = seed;
        for (const Value& row : rowsIn) acc = reducer.call({acc, row});
        return acc;
    }

private:
    KiritoVM&                 vm_;
    std::vector<PinnedHandle> rows_;   // every loaded row Dict, alive for the engine's life
};

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    // runSource returns a fresh, unrooted Handle: adopt it so it survives the next allocation.
    auto compile = [&](const char* src) { return Value::adopting(vm, vm.runSource(src)); };

    QueryEngine eng(vm);
    eng.load({"Alice",   34, "eng"});
    eng.load({"Bob",     29, "eng"});
    eng.load({"Carol",   41, "sales"});
    eng.load({"Dave",    23, "sales"});
    eng.load({"Erin",    30, "eng"});
    eng.load({"Frank",   55, "ops"});
    CHECK(eng.size() == 6);

    // ---- (a) WHERE age >= 30, then COUNT ----
    Value adults = compile(R"KI(
Function(row) -> Bool:
    return row["age"] >= 30
)KI");
    std::vector<Value> grown = eng.filter(adults);
    // Alice(34), Carol(41), Erin(30), Frank(55)
    CHECK(grown.size() == 4);

    // ---- (b) PROJECT name + dept off the filtered rows ----
    Value nameDept = compile(R"KI(
Function(row) -> Dict:
    return {"name": row["name"], "dept": row["dept"]}
)KI");
    std::vector<Value> cards = eng.project(grown, nameDept);
    CHECK(cards.size() == 4);
    // Each projection has exactly the two requested columns and no "age".
    for (Value c : cards) {
        CHECK(c.isDict());
        CHECK(c.len() == 2);
        CHECK(c.contains(Value(vm, "name")));
        CHECK(c.contains(Value(vm, "dept")));
        CHECK(!c.contains(Value(vm, "age")));
    }
    // First filtered row is Alice/eng (table order is preserved through filter+project).
    CHECK(cards.front().get("name").asStringRef("name") == "Alice");
    CHECK(cards.front().get("dept").asStringRef("dept") == "eng");

    // ---- (c) REDUCE: sum of ages over the adults via a Kirito reducer + C++ seed ----
    Value sumAges = compile(R"KI(
Function(acc, row) -> Integer:
    return acc + row["age"]
)KI");
    Value total = eng.reduce(grown, Value(vm, int64_t{0}), sumAges);
    CHECK(total.isInt());
    // 34 + 41 + 30 + 55 = 160
    CHECK(total.asInt("total") == 160);

    // Reduce over ALL rows (no filter) for a whole-table check: 34+29+41+23+30+55 = 212.
    std::vector<Value> everyone;
    {
        // A pass-through predicate to materialize the full table as a row vector.
        Value keepAll = compile("Function(row) -> Bool:\n    return True\n");
        everyone = eng.filter(keepAll);
    }
    CHECK(everyone.size() == 6);
    Value grandTotal = eng.reduce(everyone, Value(vm, int64_t{0}), sumAges);
    CHECK(grandTotal.asInt("grandTotal") == 212);

    // A reducer that builds a per-dept count Dict proves the accumulator can be any value, not just a
    // scalar — Kirito owns the shape of the fold.
    Value deptCounts = compile(R"KI(
Function(acc, row) -> Dict:
    var d = row["dept"]
    acc[d] = acc.get(d, 0) + 1
    return acc
)KI");
    // The seed is the Dict wrapper itself: Value(vm, Dict(vm).handle()) would view a temporary whose root
    // ends with the full expression.
    Value counts = eng.reduce(everyone, Dict(vm), deptCounts);
    CHECK(counts.isDict());
    CHECK(counts.get("eng").asInt("eng") == 3);
    CHECK(counts.get("sales").asInt("sales") == 2);
    CHECK(counts.get("ops").asInt("ops") == 1);
    CHECK(counts.len() == 3);

    // ---- edge: a WHERE that matches nothing gives an empty result, and folding it returns the seed ----
    {
        Value nobody = compile("Function(row) -> Bool:\n    return row[\"age\"] > 1000\n");
        std::vector<Value> none = eng.filter(nobody);
        CHECK(none.empty());
        CHECK(eng.project(none, nameDept).empty());
        Value seed(vm, "seed-not-interned");
        Value folded = eng.reduce(none, seed, sumAges);
        CHECK(folded.isString());
        CHECK(folded.asStringRef("folded") == "seed-not-interned");
    }

    // ---- an allocated (non-interned) accumulator survives every collection of the fold ----
    {
        Value bigSum = eng.reduce(everyone, Value(vm, int64_t{1000000000}), sumAges);
        CHECK(bigSum.asInt("bigSum") == 1000000212);
    }

    // ---- adversarial: a WHERE predicate that returns a non-Bool must throw ----
    {
        Value badPred = compile(R"KI(
Function(row):
    return row["age"]
)KI");
        CHECK_THROWS_MSG(eng.filter(badPred), "query: WHERE predicate must return a Bool, got 'Integer'");
    }

    // ---- adversarial: a projection that returns a non-Dict must throw ----
    {
        Value badProj = compile("Function(row):\n    return row[\"name\"]\n");
        CHECK_THROWS_MSG(eng.project(everyone, badProj), "query: projection must return a Dict, got 'String'");
    }

    // ---- adversarial: a predicate that reads a missing column throws a KeyError from Kirito ----
    {
        Value missing = compile(R"KI(
Function(row) -> Bool:
    return row["salary"] > 0
)KI");
        CHECK_THROWS_MSG(eng.filter(missing), "Dict has no key 'salary'");
    }

    return RUN_TESTS();
}
