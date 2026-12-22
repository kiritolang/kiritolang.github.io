// embed_workflow_cond.cpp — a conditional CI-style pipeline runner. C++ owns the ordered steps and
// the shared context Dict; Kirito owns each step's GATE (should this step run?) and ACTION (produce
// the next context). C++ walks the steps, skips any whose gate is false, applies the surviving
// actions, and records which steps executed — a build → test → (deploy only if tests passed and the
// branch is "main") flow.
//
// Flow per step: C++ (hand ctx to gate) → Kirito (Bool) → if true: C++ (hand ctx to action) →
// Kirito (new ctx Dict) → C++ (keep it, record the step).

#include <memory>
#include <span>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// A pipeline step: a name plus two Kirito function values — a gate and an action. A step outlives the call that
// registered it, so both are pinned: a bare Handle member is no GC root.
struct Step {
    std::string  name;
    PinnedHandle gate;    // Function(ctx: Dict) -> Bool
    PinnedHandle action;  // Function(ctx: Dict) -> Dict
};

class Pipeline {
public:
    void addStep(const std::string& name, const Value& gate, const Value& action) {
        steps_.push_back({name, PinnedHandle(gate), PinnedHandle(action)});
    }

    // Run the whole flow over a starting context. Returns the final context Dict (a rooted Value, so it outlives
    // this call); the list of executed step names is available via executed(). Value::call roots its argument
    // and its result, so no raw Handle is held across an allocation.
    Value run(const Value& startCtx) {
        Value ctx = startCtx;
        executed_.clear();
        for (const Step& s : steps_) {
            // --- gate: decide whether to run this step ---
            Value gate = s.gate.value().call({ctx});
            if (!gate.isBool())
                throw KiritoError("pipeline: gate for '" + s.name + "' must return a Bool, got '" +
                                  gate.typeName() + "'");
            if (!gate.asBool("gate"))
                continue;  // gate said no — skip, context unchanged

            // --- action: produce the next context ---
            Value next = s.action.value().call({ctx});
            if (!next.isDict())
                throw KiritoError("pipeline: action for '" + s.name + "' must return a Dict, got '" +
                                  next.typeName() + "'");
            ctx = next;                 // the new context for the following steps
            executed_.push_back(s.name);
        }
        return ctx;
    }

    const std::vector<std::string>& executed() const { return executed_; }

private:
    std::vector<Step>        steps_;
    std::vector<std::string> executed_;
};

// Build a fresh pipeline modelling build → test → deploy. The gates/actions are pure Kirito.
// runSource returns a fresh, unrooted Handle: adopt it so it survives the next allocation.
static Value compileIn(KiritoVM& vm, const char* src) { return Value::adopting(vm, vm.runSource(src)); }

static void wireBuildTestDeploy(KiritoVM& vm, Pipeline& p) {
    auto compile = [&](const char* src) { return compileIn(vm, src); };

    // build: always runs; marks the context built and records an artifact count.
    Value buildGate = compile("Function(ctx) -> Bool:\n    return True\n");
    Value buildAction = compile(R"KI(
Function(ctx) -> Dict:
    ctx["built"] = True
    ctx["artifacts"] = 3
    return ctx
)KI");

    // test: runs only if the build succeeded; passes when there are artifacts to test.
    Value testGate = compile(R"KI(
Function(ctx) -> Bool:
    return ctx.get("built", False)
)KI");
    Value testAction = compile(R"KI(
Function(ctx) -> Dict:
    ctx["tested"] = True
    ctx["tests_passed"] = ctx.get("artifacts", 0) > 0
    return ctx
)KI");

    // deploy: runs ONLY if tests passed AND the branch is "main".
    Value deployGate = compile(R"KI(
Function(ctx) -> Bool:
    return ctx.get("tests_passed", False) and ctx.get("branch", "") == "main"
)KI");
    Value deployAction = compile(R"KI(
Function(ctx) -> Dict:
    ctx["deployed"] = True
    ctx["url"] = "https://" + ctx.get("branch", "") + ".example.com"
    return ctx
)KI");

    p.addStep("build",  buildGate,  buildAction);
    p.addStep("test",   testGate,   testAction);
    p.addStep("deploy", deployGate, deployAction);
}

// A starting context for a given branch. Returns the Dict wrapper, which keeps the new Dict rooted.
static Dict startContext(KiritoVM& vm, const std::string& branch) {
    Dict d(vm);
    d.set("branch", Value(vm, branch));
    d.set("built", Value(vm, false));
    d.set("tested", Value(vm, false));
    d.set("deployed", Value(vm, false));
    return d;
}

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here

    // ---- scenario 1: branch == "main" — build, test, AND deploy all run ----
    {
        Pipeline p;
        wireBuildTestDeploy(vm, p);

        Value ctx = p.run(startContext(vm, "main"));

        // every step executed, in order
        const auto& ran = p.executed();
        CHECK(ran.size() == 3);
        CHECK(ran.at(0) == "build");
        CHECK(ran.at(1) == "test");
        CHECK(ran.at(2) == "deploy");

        // final context reflects a full, deployed run
        CHECK(ctx.get("built").asBool("built") == true);
        CHECK(ctx.get("tested").asBool("tested") == true);
        CHECK(ctx.get("tests_passed").asBool("tests_passed") == true);
        CHECK(ctx.get("deployed").asBool("deployed") == true);
        CHECK(ctx.get("artifacts").asInt("artifacts") == 3);
        CHECK(ctx.get("url").asStringRef("url") == "https://main.example.com");
    }

    // ---- scenario 2: branch == "feature" — build + test run, deploy is gated out ----
    {
        Pipeline p;
        wireBuildTestDeploy(vm, p);

        Value ctx = p.run(startContext(vm, "feature"));

        const auto& ran = p.executed();
        CHECK(ran.size() == 2);
        CHECK(ran.at(0) == "build");
        CHECK(ran.at(1) == "test");

        CHECK(ctx.get("built").asBool("built") == true);
        CHECK(ctx.get("tested").asBool("tested") == true);
        CHECK(ctx.get("tests_passed").asBool("tests_passed") == true);
        // deploy never ran: still the starting False, and no url key was ever set
        CHECK(ctx.get("deployed").asBool("deployed") == false);
        CHECK(ctx.has("url") == false);
    }

    // ---- scenario 3: a failing gate short-circuits the rest ----
    // If the build gate is False, test's gate (which reads "built") stays False too, so NOTHING runs.
    {
        Pipeline p;
        auto compile = [&](const char* src) { return compileIn(vm, src); };
        Value noGate = compile("Function(ctx) -> Bool:\n    return False\n");
        Value idAction = compile("Function(ctx) -> Dict:\n    return ctx\n");
        p.addStep("build", noGate, idAction);
        Value gate = compile("Function(ctx) -> Bool:\n    return ctx.get(\"built\", False)\n");
        p.addStep("test", gate, idAction);

        Value ctx = p.run(startContext(vm, "main"));
        CHECK(p.executed().empty());
        CHECK(ctx.get("built").asBool("built") == false);
    }

    // ---- adversarial: an action returning a non-Dict must throw ----
    {
        Pipeline p;
        auto compile = [&](const char* src) { return compileIn(vm, src); };
        Value yes = compile("Function(ctx) -> Bool:\n    return True\n");
        // action returns an Integer instead of a Dict — the runner must reject it loudly.
        Value badAction = compile("Function(ctx):\n    return 42\n");
        p.addStep("bad", yes, badAction);
        CHECK_THROWS_MSG(p.run(startContext(vm, "main")), "pipeline: action for 'bad' must return a Dict, got 'Integer'");
        CHECK(p.executed().empty());   // the failed step is not recorded
    }

    // ---- adversarial: a gate returning a non-Bool must throw ----
    {
        Pipeline p;
        auto compile = [&](const char* src) { return compileIn(vm, src); };
        Value badGate = compile("Function(ctx):\n    return \"maybe\"\n");
        Value idAction = compile("Function(ctx) -> Dict:\n    return ctx\n");
        p.addStep("weird", badGate, idAction);
        CHECK_THROWS_MSG(p.run(startContext(vm, "main")), "pipeline: gate for 'weird' must return a Bool, got 'String'");
        CHECK(p.executed().empty());
    }

    // ---- edge: an empty pipeline hands back the very context it was given ----
    {
        Pipeline p;
        Value start = startContext(vm, "main");
        Value out = p.run(start);
        CHECK(out.handle() == start.handle());
        CHECK(p.executed().empty());
    }

    // ---- a pipeline is reusable: a second run starts its record afresh ----
    {
        Pipeline p;
        wireBuildTestDeploy(vm, p);
        CHECK(p.run(startContext(vm, "main")).get("deployed").asBool("deployed") == true);
        CHECK(p.executed().size() == 3);
        Value ctx = p.run(startContext(vm, "feature"));
        CHECK(p.executed().size() == 2);
        CHECK(ctx.get("deployed").asBool("deployed") == false);
    }

    return RUN_TESTS();
}
