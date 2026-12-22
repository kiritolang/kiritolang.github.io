// embed_router.cpp — a pub/sub event router whose ROUTING is Kirito. C++ owns the topics (each a
// vector<Msg> mailbox) and the event queue; each router rule is a Kirito
// Function(event: Dict) -> List of String — the topics the event should be delivered to. Rules
// compose (a rule may return "reject") and rules may TRANSFORM an event by returning a Dict
// action `{"topic": ..., "event": <modified>}` instead of a bare topic name.
//
// Flow per event: C++ (dequeue) → for each rule → Kirito (routing decision) → C++ (deliver
// to mailboxes).

#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

struct Msg {
    std::string type;
    std::string payload;
    int64_t     priority;   // any Integer field
};

// Convert an Msg to/from a Kirito Dict — the router hands the event to Kirito, receives back a
// (possibly transformed) event Dict.
// Returns the Dict wrapper, not d.handle(): the wrapper keeps the new Dict rooted for the caller.
static Dict eventToDict(KiritoVM& vm, const Msg& e) {
    Dict d(vm);
    d.set("type",     Value(vm, e.type));
    d.set("payload",  Value(vm, e.payload));
    d.set("priority", Value(vm, e.priority));
    return d;
}
static Msg dictToEvent(Value d) {
    return { d.get("type").asStringRef("type"),
             d.get("payload").asStringRef("payload"),
             d.get("priority").asInt("priority") };
}

class Router {
public:
    explicit Router(KiritoVM& vm) : vm_(vm) {}
    // A rule outlives the call that registers it, so it is pinned: a bare Handle in a std::vector is no GC root.
    void addRule(const Value& fn) { rules_.emplace_back(fn); }
    void dispatch(const Msg& e) {
        Value ev = eventToDict(vm_, e);
        Msg current = e;
        for (const PinnedHandle& rule : rules_) {
            Value result = rule.value().call({ev});   // roots its argument and its result
            // A rule MUST return a List (or the router iterates the wrong shape). Fail loudly.
            if (!result.isList())
                throw KiritoError("router: rule must return a List, got '" + result.typeName() + "'");
            for (Value item : result.items()) {
                if (item.isString()) {
                    const std::string& topic = item.asStringRef("topic");
                    if (topic == "reject") return;
                    topics_[topic].push_back(current);
                } else if (item.isDict()) {
                    // {"topic": String, "event": Dict} — transform the event AND route it.
                    // Copy the topic String out of the temporary before it dies (Value::get
                    // returns by value, so the bound `asString` reference is dangling otherwise).
                    std::string topic = item.get("topic").asStringRef("routed topic");
                    Value evtView = item.get("event");
                    Msg transformed = dictToEvent(evtView);
                    topics_[topic].push_back(transformed);
                    current = transformed;
                    // update ev so downstream rules see the transform
                    ev = eventToDict(vm_, current);
                } else {
                    throw KiritoError("router: rule must return a List of Strings or {topic,event} Dicts");
                }
            }
        }
    }
    const std::vector<Msg>& box(const std::string& topic) const {
        static const std::vector<Msg> empty;
        auto it = topics_.find(topic);
        return it == topics_.end() ? empty : it->second;
    }

private:
    KiritoVM& vm_;
    std::vector<PinnedHandle> rules_;
    std::unordered_map<std::string, std::vector<Msg>> topics_;
};

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    // runSource returns a fresh, unrooted Handle: adopt it so it survives the next allocation.
    auto compile = [&](const char* src) { return Value::adopting(vm, vm.runSource(src)); };

    Router r(vm);
    // Rule 1: everything with priority >= 10 routes to "high"; otherwise no opinion (empty list).
    r.addRule(compile(R"KI(
Function(ev) -> List:
    if ev["priority"] >= 10:
        return ["high"]
    return []
)KI"));
    // Rule 2: route by TYPE — "log"/"trace" → "logs" mailbox; "error" → "logs" AND "alerts".
    r.addRule(compile(R"KI(
Function(ev) -> List:
    if ev["type"] == "log" or ev["type"] == "trace":
        return ["logs"]
    if ev["type"] == "error":
        return ["logs", "alerts"]
    return []
)KI"));
    // Rule 3: TRANSFORM — every event also lands on "audit" with the payload prefixed. Uses the
    // {"topic": ..., "event": ...} shape so downstream inspectors would see the modified event.
    r.addRule(compile(R"KI(
Function(ev) -> List:
    var mod = {"type": ev["type"], "payload": "AUDIT:" + ev["payload"], "priority": ev["priority"]}
    return [{"topic": "audit", "event": mod}]
)KI"));

    r.dispatch({"log",   "user-login",   1});
    r.dispatch({"error", "disk-full",    99});
    r.dispatch({"trace", "cache-miss",   3});
    r.dispatch({"metric","cpu=48",       5});

    // ---- verifications ----
    // "high" gets only the disk-full error (priority 99)
    CHECK(r.box("high").size() == 1);
    CHECK(r.box("high").at(0).type == "error");

    // "logs" gets log + trace + error
    CHECK(r.box("logs").size() == 3);
    // "alerts" gets only the error
    CHECK(r.box("alerts").size() == 1);
    CHECK(r.box("alerts").at(0).payload == "disk-full");

    // "audit" gets EVERY event with the payload prefix
    CHECK(r.box("audit").size() == 4);
    for (const auto& e : r.box("audit"))
        CHECK(e.payload.rfind("AUDIT:", 0) == 0);
    // A topic not mentioned by any rule stays empty
    CHECK(r.box("nowhere").empty());

    // ---- rejection short-circuits: a rule returning "reject" drops the event ----
    {
        Router r2(vm);
        r2.addRule(compile(R"KI(
Function(ev) -> List:
    if ev["type"] == "banned":
        return ["reject"]
    return ["all"]
)KI"));
        r2.dispatch({"ok",     "keep-me",  0});
        r2.dispatch({"banned", "drop-me",  0});
        CHECK(r2.box("all").size() == 1);
        CHECK(r2.box("all").at(0).payload == "keep-me");
    }

    // ---- adversarial: rule that returns a non-list throws cleanly ----
    {
        Router r3(vm);
        r3.addRule(compile("Function(ev): return \"not-a-list\"\n"));
        CHECK_THROWS_MSG(r3.dispatch({"x", "y", 0}), "router: rule must return a List, got 'String'");
    }

    // ---- adversarial: transform emits a malformed Dict (missing "event") ----
    {
        Router r4(vm);
        r4.addRule(compile("Function(ev): return [{\"topic\": \"a\"}]\n"));
        CHECK_THROWS_MSG(r4.dispatch({"x", "y", 0}), "Dict has no key 'event'");
        CHECK(r4.box("a").empty());   // nothing delivered by the failed transform
    }

    // ---- adversarial: a List element that is neither a topic nor a {topic,event} Dict ----
    {
        Router r4b(vm);
        r4b.addRule(compile("Function(ev): return [\"ok\", 1000]\n"));
        CHECK_THROWS_MSG(r4b.dispatch({"x", "y", 0}),
                         "router: rule must return a List of Strings or {topic,event} Dicts");
        CHECK(r4b.box("ok").size() == 1);   // the element before the bad one was already delivered
    }

    // ---- a transform is what later rules see: rule B routes by the payload rule A rewrote ----
    {
        Router r6(vm);
        r6.addRule(compile(R"KI(
Function(ev) -> List:
    var mod = {"type": ev["type"], "payload": "rewritten-" + ev["payload"], "priority": ev["priority"] * 1000}
    return [{"topic": "first", "event": mod}]
)KI"));
        r6.addRule(compile("Function(ev): return [ev[\"payload\"]]\n"));
        r6.dispatch({"t", "orig", 7});
        CHECK(r6.box("first").size() == 1);
        CHECK(r6.box("first").at(0).payload == "rewritten-orig");
        CHECK(r6.box("rewritten-orig").size() == 1);
        CHECK(r6.box("rewritten-orig").at(0).priority == 7000);
        CHECK(r6.box("orig").empty());
    }

    // ---- deterministic ordering: rules run in registration order, delivery goes into
    //      per-topic vectors in dispatch order ----
    {
        Router r5(vm);
        r5.addRule(compile("Function(ev): return [\"order\"]\n"));
        for (int i = 0; i < 5; ++i) r5.dispatch({"n", std::to_string(i), i});
        CHECK(r5.box("order").size() == 5);
        for (std::size_t i = 0; i < 5; ++i)
            CHECK(r5.box("order").at(i).payload == std::to_string(i));
    }

    return RUN_TESTS();
}
