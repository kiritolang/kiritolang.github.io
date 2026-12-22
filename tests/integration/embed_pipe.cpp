// embed_pipe.cpp — a streaming data pipeline. C++ owns the source stream (a bounded vector of
// items) and the sink (a collector); the intermediate stages are Kirito Function(item) (returning any type)
// transforms. A stage may FILTER by returning a special sentinel Handle (`vm.none()` — mapped to
// "drop this item"), TRANSFORM by returning any other value, or FAN-OUT by returning a List
// (each element continues down the pipeline). The engine chains them so a fan-out stage before a
// filter really does emit multiple items.
//
// Flow per item: C++ (source.next) → for each stage → Kirito (transform) → C++ (routing) →
// Kirito (next stage) → C++ (sink.append) — repeated `n_items × n_stages` times.

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// Rooting: the stages and the sink outlive every call, so they are PinnedHandles (a bare Handle in a
// std::vector is invisible to the collector). Items in flight are Values: a stage's fresh result is
// adopted, and a fan-out's elements come from items(), whose snapshot Values root themselves.
class Pipeline {
public:
    explicit Pipeline(KiritoVM& vm) : vm_(vm) {}
    void addStage(Handle fn) { stages_.emplace_back(vm_, fn); }
    // Push every element of `src` through every stage, sinking whatever survives.
    void run(const std::vector<Value>& src) {
        for (const Value& x : src) drive({x});
    }
    const std::vector<PinnedHandle>& sink() const { return sink_; }

private:
    void drive(std::vector<Value> items) {
        for (const PinnedHandle& stage : stages_) {
            std::vector<Value> next;
            for (const Value& it : items) {
                std::array<Handle, 1> args{it.handle()};
                Value out = Value::adopting(vm_, vm_.arena().deref(stage).call(vm_, args));
                if (out.isNone()) continue;                       // filter drops
                if (out.isList()) {
                    for (Value v : out.items()) next.push_back(v);   // fan-out
                } else {
                    next.push_back(out);                           // transform
                }
            }
            items = std::move(next);
            if (items.empty()) return;
        }
        for (const Value& x : items) sink_.emplace_back(x);
    }
    KiritoVM& vm_;
    std::vector<PinnedHandle> stages_;
    std::vector<PinnedHandle> sink_;
};

// What a call threw, as text. `throw <value>` arrives as a KiritoThrow whose what() is a generic label;
// its payload is a raw Handle that nothing roots once the VM unwound, so it is pinned before anything
// else can allocate.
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
    return "(no exception)";
}

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    // runSource's fresh Handle is adopted; addStage pins its own copy for as long as the pipeline lives.
    auto compile = [&](const char* src) { return Value::adopting(vm, vm.runSource(src)); };
    // Integers from `base` up: values above 256 are allocated (not interned), so a missed root shows.
    auto ints = [&](int64_t base, int64_t n) {
        std::vector<Value> xs;
        for (int64_t i = 0; i < n; ++i) xs.emplace_back(vm, base + i);
        return xs;
    };
    auto sinkInts = [&](const Pipeline& pl) {
        std::vector<int64_t> xs;
        for (const PinnedHandle& h : pl.sink()) xs.push_back(h.value().asInt("sink item"));
        return xs;
    };

    // Stage 1: keep even Integers, drop odd (filter — returns None to signal "drop").
    Value sKeepEven = compile(R"KI(
Function(x):
    if type(x) != "Integer":
        return None
    if x % 2 == 1:
        return None
    return x
)KI");
    // Stage 2: double each survivor (transform).
    Value sDouble = compile("Function(x): return x * 2\n");
    // Stage 3: fan-out — emit both x AND x+1.
    Value sFanout = compile("Function(x): return [x, x + 1]\n");
    // Stage 4: format as a String (final projection).
    Value sFmt = compile("Function(x): return \"v=\" + String(x)\n");

    Pipeline p(vm);
    p.addStage(sKeepEven);
    p.addStage(sDouble);
    p.addStage(sFanout);
    p.addStage(sFmt);

    p.run(ints(1000, 8));

    // 1000..1007 → keep even → 1000,1002,1004,1006 → double → 2000,2004,2008,2012
    // → fanout → 2000,2001,2004,2005,2008,2009,2012,2013 → "v=2000", ...
    const auto& out = p.sink();
    CHECK(out.size() == 8);
    std::vector<std::string> got;
    for (const PinnedHandle& h : out) got.push_back(h.value().asStringRef("sink item"));
    std::vector<std::string> want{"v=2000","v=2001","v=2004","v=2005","v=2008","v=2009","v=2012","v=2013"};
    CHECK(got == want);

    // ---- empty input yields empty sink ----
    {
        Pipeline p2(vm);
        p2.addStage(sDouble);
        p2.run({});
        CHECK(p2.sink().empty());
    }

    // ---- everything filtered out: sink stays empty (short-circuits the rest of the pipeline) ----
    {
        Pipeline p3(vm);
        p3.addStage(compile("Function(x): return None\n"));
        // Never runs: had it run, its throw would escape run().
        p3.addStage(compile("Function(x): throw \"a stage after a full filter must not run\"\n"));
        CHECK(thrownPayload(vm, [&] { p3.run(ints(1000, 2)); }) == "(no exception)");
        CHECK(p3.sink().empty());
    }

    // ---- a stage that returns None-then-value mid-run keeps the pipeline going per-item ----
    {
        Pipeline p4(vm);
        p4.addStage(compile(R"KI(
Function(x):
    if x == 5:
        return None
    return x
)KI"));
        p4.run(ints(0, 10));
        CHECK(p4.sink().size() == 9);   // 0..9 minus 5
        CHECK(sinkInts(p4) == (std::vector<int64_t>{0, 1, 2, 3, 4, 6, 7, 8, 9}));
    }

    // ---- adversarial: a stage that throws propagates cleanly ----
    {
        Pipeline p5(vm);
        p5.addStage(compile("Function(x): throw \"pipeline burst\"\n"));
        CHECK(thrownPayload(vm, [&] { p5.run(ints(1000, 1)); }) == "pipeline burst");
        CHECK(p5.sink().empty());
    }

    // ---- a fan-out to an empty List drops the item, like a filter ----
    {
        Pipeline p7(vm);
        p7.addStage(compile("Function(x): return [] if x % 2 == 0 else [x, x]\n"));
        p7.run(ints(1000, 4));
        CHECK(sinkInts(p7) == (std::vector<int64_t>{1001, 1001, 1003, 1003}));
    }

    // ---- deep pipeline (many stages, each identity): output should equal input untouched ----
    {
        Pipeline p6(vm);
        Value identity = compile("Function(x): return x\n");
        for (int i = 0; i < 20; ++i) p6.addStage(identity);
        std::vector<Value> in = ints(1000, 5);
        p6.run(in);
        CHECK(p6.sink().size() == 5);
        CHECK(sinkInts(p6) == (std::vector<int64_t>{1000, 1001, 1002, 1003, 1004}));
        // Identity hands back the very same objects: handle equality is identity.
        for (std::size_t i = 0; i < 5; ++i)
            CHECK(p6.sink()[i].handle() == in[i].handle());
    }

    return RUN_TESTS();
}
