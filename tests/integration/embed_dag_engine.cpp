// embed_dag_engine.cpp — a small data-flow DAG scheduler. C++ owns the graph structure (nodes +
// their edges + topological ordering + a materialised value table); each node's TRANSFORM is a
// Kirito function. Flow bounces bar-per-bar: C++ resolves the next ready node → gathers its
// dependency values from the table → hands them to Kirito → stores the returned value.
//
// The C++ side registers a native `dag` module that exposes a `print` helper the transforms use
// for their own status output (unused in this test, kept as a sanity check that a Kirito node
// can call BACK into C++). The graph exercised: read → parse → double → sum → format.
//   A =         4200                      (constant node in C++'s value table before .run)
//   B = parse(A) = "4200"                 (Kirito casts to a String)
//   C = double(A) = 8400                  (Kirito integer arithmetic)
//   D = double(C) = 16800                 (chain of two doublings)
//   E = sum(A, B, C, D) = 29400           (Kirito reduces a mixed-type list of dep values)
//   F = format(E) = "29,400"              (Kirito formats the final result with a thousands separator)
// The values are above 256 on purpose: smaller Integers are interned and never collected, so they
// would not show a missing root.

#include <algorithm>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// A node outlives every call that touches it, so its Kirito values are PINNED (a bare Handle in a
// std::vector is not a GC root). Copying a Node pins again; the copy owns its own pins.
struct Node {
    std::string name;
    std::vector<std::string> deps;    // names of predecessor nodes
    PinnedHandle fn;                  // Kirito Function; empty means "input constant"
    PinnedHandle value;               // set once after this node runs; used by successors
};

// Topological sort by Kahn's algorithm. Throws on a cycle so the embedder can wrap it.
static std::vector<std::string> topoOrder(const std::vector<Node>& nodes) {
    std::unordered_map<std::string, int> indeg;
    std::unordered_map<std::string, std::vector<std::string>> succ;
    for (const auto& n : nodes) {
        indeg.emplace(n.name, 0);
        succ.emplace(n.name, std::vector<std::string>{});
    }
    for (const auto& n : nodes) {
        for (const auto& d : n.deps) {
            if (!indeg.count(d)) throw std::runtime_error("dag: unknown dep '" + d + "' for node '" + n.name + "'");
            succ[d].push_back(n.name);
            ++indeg[n.name];
        }
    }
    std::vector<std::string> q, order;
    for (const auto& [k, v] : indeg) if (v == 0) q.push_back(k);
    std::sort(q.begin(), q.end());   // deterministic ordering when ties
    while (!q.empty()) {
        auto cur = q.back();
        q.pop_back();
        order.push_back(cur);
        auto ss = succ[cur];
        std::sort(ss.begin(), ss.end());
        for (const auto& s : ss)
            if (--indeg[s] == 0) q.push_back(s);
    }
    if (order.size() != nodes.size())
        throw std::runtime_error("dag: cycle detected (only " + std::to_string(order.size()) +
                                 "/" + std::to_string(nodes.size()) + " nodes ordered)");
    return order;
}

// Execute a graph: for each node in topo order, gather its dep values as a Kirito List and call
// its transform Function(list) (returning any type). The result is stored back in the node's `value` slot.
static void runGraph(KiritoVM& vm, std::vector<Node>& nodes) {
    auto order = topoOrder(nodes);
    std::unordered_map<std::string, std::size_t> idx;
    for (std::size_t i = 0; i < nodes.size(); ++i) idx[nodes[i].name] = i;

    for (const auto& name : order) {
        Node& n = nodes[idx[name]];
        if (!n.fn.pinned()) continue;   // input node — value is already set
        List depL(vm);                  // the List wrapper roots the argument list it made
        for (const auto& dName : n.deps) {
            const Node& dNode = nodes[idx[dName]];
            depL.push(dNode.value);
        }
        std::array<Handle, 1> args{depL.handle()};
        // The raw call's result is fresh and unrooted: pin it straight away, before anything allocates.
        n.value = PinnedHandle(vm, vm.arena().deref(n.fn).call(vm, args));
    }
}

struct DagModule : NativeModule {
    std::string name() const override { return "dag"; }
    void setup(ModuleBuilder& m) override {
        // A small trace primitive the Kirito nodes may call; we don't assert its output here, we
        // just prove the callback path exists.
        m.fn("trace", {{"label", "String"}, {"value"}}, "None",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "trace");
                 (void)args.at(0).asStringRef("label");
                 (void)args.at(1);
                 return vm.none();
             });
    }
};

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    vm.install<DagModule>();

    // Kirito transforms — each takes a List of dep values, returns any value.
    // runSource hands back a fresh, unrooted handle; adopt it so the next runSource cannot collect it.
    auto compile = [&](const char* src) { return Value::adopting(vm, vm.runSource(src)); };
    auto input = [&](int64_t x) { return PinnedHandle(Value(vm, x)); };

    // parse: cast the sole dep to a String
    Value fParse   = compile("Function(deps): return String(deps[0])");
    // double: multiply the sole dep by two (works on Integer)
    Value fDouble  = compile("Function(deps): return deps[0] * 2");
    // sum: fold the deps with a running Integer accumulator (String deps are ignored)
    Value fSum     = compile(R"KI(
Function(deps):
    var acc = 0
    for d in deps:
        if type(d) == "Integer":
            acc = acc + d
    return acc
)KI");
    // format: format(n, ",") — the final rendered String, calling BACK into a Kirito builtin
    Value fFormat  = compile(R"KI(
var dag = import("dag")
Function(deps):
    var r = format(deps[0], ",")
    dag.trace("format", r)
    return r
)KI");

    // Build the graph. A is a constant input; B/C/D/E/F are Kirito-computed.
    std::vector<Node> nodes;
    nodes.push_back({"A", {},                {},                    input(4200)});
    nodes.push_back({"B", {"A"},             PinnedHandle(fParse),  {}});
    nodes.push_back({"C", {"A"},             PinnedHandle(fDouble), {}});
    nodes.push_back({"D", {"C"},             PinnedHandle(fDouble), {}});
    nodes.push_back({"E", {"A","B","C","D"}, PinnedHandle(fSum),    {}});
    nodes.push_back({"F", {"E"},             PinnedHandle(fFormat), {}});

    runGraph(vm, nodes);
    // Read back and verify each stage.
    auto by = [&](const char* name) {
        for (auto& n : nodes) if (n.name == name) return n.value.value();
        throw std::runtime_error("node not found");
    };
    CHECK(by("A").asInt("A") == 4200);
    CHECK(by("B").asStringRef("B") == "4200");
    CHECK(by("C").asInt("C") == 8400);
    CHECK(by("D").asInt("D") == 16800);
    CHECK(by("E").asInt("E") == 4200 + 8400 + 16800);    // "4200" is skipped by the type check
    CHECK(by("F").asStringRef("F") == "29,400");

    // ---- adversarial: a cycle throws cleanly before any node runs ----
    {
        std::vector<Node> cyc;
        cyc.push_back({"X", {"Y"}, PinnedHandle(fDouble), {}});
        cyc.push_back({"Y", {"X"}, PinnedHandle(fDouble), {}});
        CHECK_THROWS_MSG(runGraph(vm, cyc), "dag: cycle detected (only 0/2 nodes ordered)");
        CHECK(!cyc[0].value.pinned() && !cyc[1].value.pinned());   // nothing ran
    }
    // ---- a cycle downstream of a valid prefix: the prefix is ordered, the cycle is not ----
    {
        std::vector<Node> cyc;
        cyc.push_back({"S", {},         {},                    input(1000)});
        cyc.push_back({"X", {"S", "Y"}, PinnedHandle(fDouble), {}});
        cyc.push_back({"Y", {"X"},      PinnedHandle(fDouble), {}});
        CHECK_THROWS_MSG(runGraph(vm, cyc), "dag: cycle detected (only 1/3 nodes ordered)");
    }
    // ---- adversarial: an unknown dep throws with the offending pair named ----
    {
        std::vector<Node> bad;
        bad.push_back({"P", {"Q"}, PinnedHandle(fDouble), {}});
        CHECK_THROWS_MSG(runGraph(vm, bad), "dag: unknown dep 'Q' for node 'P'");
    }
    // ---- adversarial: a Kirito transform that throws propagates cleanly across the boundary ----
    // Kirito's `throw <value>` unwinds as a KiritoThrow (a plain struct, not std::exception —
    // the embedder that wants a payload can `catch (KiritoThrow& t)` and stringify t.value). We
    // verify the payload and that the graph didn't corrupt its `value` slots.
    {
        Value boom = compile("Function(deps): throw \"boom\"\n");
        std::vector<Node> g;
        g.push_back({"S", {},    {},                 input(1000)});
        g.push_back({"T", {"S"}, PinnedHandle(boom), {}});
        try {
            runGraph(vm, g);
            CHECK(false && "expected a throw");
        } catch (const KiritoError&) {
            CHECK(false && "expected the thrown value (KiritoThrow), got a KiritoError");
        } catch (const KiritoThrow& t) {
            PinnedHandle payload(vm, t.value);   // root the thrown value before anything allocates
            CHECK(payload.value().str() == "boom");
        } catch (...) {
            CHECK(false && "expected KiritoThrow, got something else");
        }
        CHECK(g[0].value.value().asInt("S") == 1000);   // the input slot is untouched
        CHECK(!g[1].value.pinned());                      // the failed node stored no value
    }

    // ---- multi-source topology: two independent inputs feeding a common node ----
    {
        Value add = compile("Function(deps): return deps[0] + deps[1]");
        std::vector<Node> g;
        g.push_back({"X", {},        {},                input(1000)});
        g.push_back({"Y", {},        {},                input(2000)});
        g.push_back({"Z", {"X","Y"}, PinnedHandle(add), {}});
        runGraph(vm, g);
        CHECK(g[2].value.value().asInt("Z") == 3000);
    }

    // ---- deterministic replay: running the same graph twice yields the same values ----
    {
        std::vector<Node> a = nodes;    // reuse the outer nodes (values may already be set —
        for (auto& n : a) if (!n.deps.empty()) n.value.reset();   // clear derived values
        runGraph(vm, a);
        for (auto& n : a)
            if (n.name == "F")
                CHECK(n.value.value().asStringRef("replay F") == "29,400");
        CHECK(by("F").asStringRef("F") == "29,400");   // the original graph's pins are independent
    }
    return RUN_TESTS();
}
