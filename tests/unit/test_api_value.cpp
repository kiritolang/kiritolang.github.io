// The value layer of the C++ embedding API (docs/pages/11-cpp-api.md, section 5): every constructor of Value and
// of the typed wrappers Bool / Integer / Float / String / Bytes / List / Dict / Set, their reads, the error each
// misuse reports (wrong kind, empty Value, out of range, unhashable or NaN key, unsigned above 2**63 - 1, integer
// overflow), and Args. Why C++ and not a .ki golden: Value, the wrappers and Args are C++ classes; their
// overloads, their `who` labels and their empty state have no Kirito spelling. runSource only creates the
// Kirito objects these wrappers are pointed at.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

constexpr int64_t kMin = std::numeric_limits<int64_t>::min();
constexpr int64_t kMax = std::numeric_limits<int64_t>::max();
constexpr unsigned long long kTwo63 = 9223372036854775808ull;

void primitiveConstructors() {
    KiritoVM vm;
    // Value(vm, x) picks the Kirito type from the C++ type.
    CHECK(Value(vm, 42).isInt() && Value(vm, 42).asInt() == 42);
    CHECK(Value(vm, 42u).asInt() == 42);
    CHECK(Value(vm, -42L).asInt() == -42);
    CHECK(Value(vm, -42LL).asInt() == -42);
    CHECK(Value(vm, 42UL).asInt() == 42);
    CHECK(Value(vm, 42ULL).asInt() == 42);
    CHECK(Value(vm, static_cast<short>(-7)).asInt() == -7);
    CHECK(Value(vm, 2.5).isFloat() && Value(vm, 2.5).asFloat() == 2.5);
    CHECK(Value(vm, 2.5f).isFloat() && Value(vm, 2.5f).asFloat() == 2.5);
    CHECK(Value(vm, true).isBool() && Value(vm, true).asBool());
    CHECK(Value(vm, "lit").asStringRef() == "lit");
    CHECK(Value(vm, std::string("str")).asStringRef() == "str");
    CHECK(Value(vm, std::string_view("view")).asStringRef() == "view");
    CHECK(Value(vm, nullptr).isNone() && Value::None(vm).isNone());
    CHECK(Value(vm, nullptr).handle() == vm.none());
    // The int64 limits, signed and as unsigned.
    CHECK(Value(vm, kMin).asInt() == kMin && Value(vm, kMax).asInt() == kMax);
    CHECK(Value(vm, static_cast<unsigned long long>(kMax)).asInt() == kMax);
    CHECK(Integer(vm, static_cast<unsigned long long>(kMax)).value() == kMax);
    // An unsigned value above 2**63 - 1 throws instead of becoming negative: every route that takes one.
    const char* overflow = "integer overflow: 9223372036854775808 is out of the Integer range";
    CHECK_THROWS_MSG(Value(vm, kTwo63), overflow);
    CHECK_THROWS_MSG(Integer(vm, kTwo63), overflow);
    CHECK_THROWS_MSG(Value(vm, std::numeric_limits<unsigned long long>::max()),
                     "integer overflow: 18446744073709551615 is out of the Integer range");
    CHECK_THROWS_MSG(List(vm, {1, kTwo63}), overflow);
    CHECK_THROWS_MSG(Set(vm, {kTwo63}), overflow);
    CHECK_THROWS_MSG(Dict(vm, {{"k", kTwo63}}), overflow);
    CHECK_THROWS_MSG(Value(vm, "f").call({kTwo63}), overflow);
    {
        List xs(vm);
        CHECK_THROWS_MSG(xs.push(kTwo63), overflow);
        CHECK(xs.empty());
        Dict d(vm);
        CHECK_THROWS_MSG(d.set("k", kTwo63), overflow);
        CHECK(d.empty());
    }
    // Strings are byte-exact.
    const std::string nul("a\0b", 3);
    CHECK(Value(vm, nul).asStringRef() == nul && String(vm, nul).size() == 3);
    CHECK(Value(vm, "").asStringRef().empty() && String(vm, "").empty());
    // A wrapper passed to Value(vm, w) is the same view, not a new value.
    List l(vm, {1});
    CHECK(Value(vm, l).handle() == l.handle());
    // Value::adopting roots a handle nothing else roots.
    vm.setGcThreshold(1);
    Value adopted = Value::adopting(vm, vm.makeString("fresh"));
    for (int i = 0; i < 20; ++i) Value(vm, 1000.5 + i);
    CHECK(adopted.asStringRef() == "fresh");
}

void emptyValue() {
    KiritoVM vm;
    Value v;
    CHECK(!v.bound());
    CHECK(v.handle() == Handle{});
    const char* msg = "uninitialised Value (no VM)";
    CHECK_THROWS_MSG(v.vm(), msg);
    CHECK_THROWS_MSG(v.kind(), msg);
    CHECK_THROWS_MSG(v.typeName(), msg);
    CHECK_THROWS_MSG(v.truthy(), msg);
    CHECK_THROWS_MSG(v.str(), msg);
    CHECK_THROWS_MSG(v.isNone(), msg);
    CHECK_THROWS_MSG(v.asInt(), msg);
    CHECK_THROWS_MSG(v.asList(), msg);
    CHECK_THROWS_MSG(v.tryList(), msg);
    CHECK_THROWS_MSG(v.len(), msg);
    CHECK_THROWS_MSG(v.items(), msg);
    CHECK_THROWS_MSG(v.hash(), msg);
    CHECK_THROWS_MSG(v.call({}), msg);
    CHECK_THROWS_MSG(v.getAttr("x"), msg);
    CHECK_THROWS_MSG(v.setAttr("x", Value(vm, 1)), msg);
    CHECK_THROWS_MSG(v.at(0), msg);
    CHECK_THROWS_MSG(v.has("k"), msg);
    CHECK_THROWS_MSG(v + Value(vm, 1), msg);
    CHECK_THROWS_MSG(-v, msg);
    CHECK_THROWS_MSG(v == Value(vm, 1), msg);
    CHECK_THROWS_MSG(static_cast<bool>(v), msg);
    // An empty right operand is reported as such, before its {0, 0} handle could be read.
    CHECK_THROWS_MSG(Value(vm, 1) + v, msg);
    CHECK_THROWS_MSG(Value(vm, 1) == v, msg);
    CHECK_THROWS_MSG(List(vm).push(v), msg);
    CHECK_THROWS_MSG(Dict(vm).set(v, Value(vm, 1)), msg);
    CHECK_THROWS_MSG(List(vm, {v}), msg);
    // Every typed wrapper's default constructor is an empty view too.
    CHECK_THROWS_MSG(List().size(), msg);
    CHECK_THROWS_MSG(Dict().size(), msg);
    CHECK_THROWS_MSG(Set().size(), msg);
    CHECK_THROWS_MSG(String().size(), msg);
    CHECK_THROWS_MSG(Bytes().size(), msg);
    CHECK_THROWS_MSG(Integer().value(), msg);
    CHECK_THROWS_MSG(Float().value(), msg);
    CHECK_THROWS_MSG(Bool().value(), msg);
    // Assigning a bound Value to an empty one makes it usable.
    v = Value(vm, 5);
    CHECK(v.bound() && v.asInt() == 5);
}

// A Handle is a bare index into one VM's arena, so a Value of VM `b` read in VM `a` names an unrelated object
// there. Every operation that combines two Values compares their VMs and names itself in the error.
void aValueOfAnotherVmIsRejected() {
    KiritoVM a, b;
    Value x(a, 1000), y(b, 2000);                        // boxed (not interned) Integers
    // The danger is real: b's handle is a live slot of a as well, holding something else.
    CHECK(a.arena().holds(y.handle()) && b.arena().holds(x.handle()));
    const auto foreign = [](const char* who) { return std::string(who) + ": the Value belongs to another KiritoVM"; };
    CHECK_THROWS_MSG(x + y, foreign("Value::operator+").c_str());
    CHECK_THROWS_MSG(x - y, foreign("Value::operator-").c_str());
    CHECK_THROWS_MSG(x * y, foreign("Value::operator*").c_str());
    CHECK_THROWS_MSG(x / y, foreign("Value::operator/").c_str());
    CHECK_THROWS_MSG(x % y, foreign("Value::operator%").c_str());
    CHECK_THROWS_MSG(x.floordiv(y), foreign("Value::floordiv").c_str());
    CHECK_THROWS_MSG(x.pow(y), foreign("Value::pow").c_str());
    CHECK_THROWS_MSG(x == y, foreign("Value::operator==").c_str());
    CHECK_THROWS_MSG(x != y, foreign("Value::operator!=").c_str());
    CHECK_THROWS_MSG(x < y, foreign("Value::operator<").c_str());
    CHECK_THROWS_MSG(x <= y, foreign("Value::operator<=").c_str());
    CHECK_THROWS_MSG(x > y, foreign("Value::operator>").c_str());
    CHECK_THROWS_MSG(x >= y, foreign("Value::operator>=").c_str());
    CHECK_THROWS_MSG(x.equals(y), foreign("Value::equals").c_str());
    CHECK_THROWS_MSG(Value::adopting(a, a.runSource("[1]\n")).contains(y), foreign("Value::contains").c_str());
    // Re-hosting a Value on another VM.
    CHECK_THROWS_MSG(Value(a, y), foreign("Value(vm, value)").c_str());
    CHECK_THROWS_MSG(Value(a, String(b, "s")), foreign("Value(vm, value)").c_str());
    // Attributes and calls.
    Value obj = Value::adopting(a, a.runSource("class P:\n    var f = 0\nP()\n"));
    CHECK_THROWS_MSG(obj.setAttr("f", y), foreign("Value::setAttr").c_str());
    CHECK(obj.getAttr("f").asInt() == 0);                // nothing was written
    Value f = Value::adopting(a, a.runSource("Function(v): return v\n"));
    CHECK_THROWS_MSG(f.call({y}), foreign("a List, Dict, Set or call argument list").c_str());
    CHECK(f.call({x}).asInt() == 1000);
    // Containers: construction, insertion and lookups, none of which changes the container.
    CHECK_THROWS_MSG(List(a, {1, y}), foreign("a List, Dict, Set or call argument list").c_str());
    CHECK_THROWS_MSG(Set(a, {y}), foreign("a List, Dict, Set or call argument list").c_str());
    CHECK_THROWS_MSG(Dict(a, {{"k", y}}), foreign("a List, Dict, Set or call argument list").c_str());
    CHECK_THROWS_MSG(Dict(a, {{y, 1}}), foreign("a List, Dict, Set or call argument list").c_str());
    List xs(a, {1, 2});
    CHECK_THROWS_MSG(xs.push(y), foreign("List::push").c_str());
    CHECK_THROWS_MSG(xs.push(String(b, "s")), foreign("Value(vm, value)").c_str());
    CHECK_THROWS_MSG(xs.set(0, y), foreign("List::set").c_str());
    CHECK_THROWS_MSG(xs.contains(y), foreign("Value::contains").c_str());
    CHECK(xs.str() == "[1, 2]");
    Dict d(a, {{"k", 1}});
    Value key(b, "k");
    CHECK_THROWS_MSG(d.set(key, x), foreign("Dict::set").c_str());
    CHECK_THROWS_MSG(d.set(Value(a, "k"), y), foreign("Dict::set").c_str());
    CHECK_THROWS_MSG(d.set("k", y), foreign("Value(vm, value)").c_str());
    CHECK_THROWS_MSG(d.at(key), foreign("Dict::at").c_str());
    CHECK_THROWS_MSG(d[key], foreign("Dict::at").c_str());
    CHECK_THROWS_MSG(d.get(key, x), foreign("Dict::get").c_str());
    CHECK_THROWS_MSG(d.tryGet(key), foreign("Dict::tryGet").c_str());
    CHECK_THROWS_MSG(d.contains(key), foreign("Dict::contains").c_str());
    CHECK_THROWS_MSG(d.has(key), foreign("Dict::contains").c_str());
    CHECK_THROWS_MSG(d.remove(key), foreign("Dict::remove").c_str());
    CHECK(d.str() == "{'k': 1}");
    Set st(a, {1});
    CHECK_THROWS_MSG(st.add(y), foreign("Set::add").c_str());
    CHECK_THROWS_MSG(st.contains(y), foreign("Set::contains").c_str());
    CHECK_THROWS_MSG(st.discard(y), foreign("Set::discard").c_str());
    CHECK(st.str() == "{1}");
    // Reads that never put the other Value's handle into this VM stay allowed: each side reads its own VM.
    CHECK(Integer(a, 3).compare(Value(b, 3.0)) && Float(a, 2.5).compare(Value(b, 2.5)));
    CHECK((String(a, "p") + String(b, "q")).utf8() == "pq");
    CHECK(d.get(Value(a, "zz"), y).asInt() == 2000);      // an absent key returns the default as given
    // The same operations within one VM are unaffected.
    CHECK((x + Value(a, 1)).asInt() == 1001 && x < Value(a, 2000) && Value(a, x).asInt() == 1000);
    CHECK(d.set(Value(a, "m"), x).at(Value(a, "m")).asInt() == 1000);
}

void kindTestsAndReads() {
    KiritoVM vm;
    RootScope rs(vm);
    Value i(vm, 1), f(vm, 1.5), b(vm, false), s(vm, "s"), n = Value::None(vm);
    Value l(vm, rs.add(vm.runSource("[1]\n"))), d(vm, rs.add(vm.runSource("{\"a\": 1}\n")));
    Value st(vm, rs.add(vm.runSource("Set([1])\n"))), by(vm, rs.add(vm.runSource("Bytes([1])\n")));
    Value fn(vm, rs.add(vm.runSource("Function(): return 1\n")));
    CHECK(i.isInt() && i.isNumber() && !i.isFloat() && !i.isBool());
    CHECK(f.isFloat() && f.isNumber() && !f.isInt());
    CHECK(b.isBool() && !b.isNumber() && !b.isInt());                // Bool is not a number
    CHECK(s.isString() && !s.isBytes());
    CHECK(by.isBytes() && !by.isString() && !by.isList());
    CHECK(l.isList() && !l.isSet() && !l.isDict());
    CHECK(d.isDict() && st.isSet() && n.isNone());
    CHECK(i.kind() == ValueKind::Integer && fn.kind() == ValueKind::Function);
    CHECK(by.kind() == ValueKind::Instance);                         // Bytes is a NativeClass
    CHECK(i.typeName() == "Integer" && by.typeName() == "Bytes" && fn.typeName() == "Function");
    CHECK(!n.truthy() && !b.truthy() && !Value(vm, 0).truthy() && !Value(vm, "").truthy());
    CHECK(i.truthy() && s.truthy() && fn.truthy());
    CHECK(!Value(vm, rs.add(vm.runSource("[]\n"))).truthy());
    CHECK(static_cast<bool>(i) && !b && !!s);
    // Scalar reads: asFloat takes an Integer too; `who` names the caller.
    CHECK(i.asFloat() == 1.0 && f.asFloat() == 1.5);
    CHECK(Value(vm, kMax).asFloat() == 9223372036854775807.0);
    CHECK_THROWS_MSG(s.asInt("count"), "count expected Integer, got 'String'");
    CHECK_THROWS_MSG(f.asInt(), "value expected Integer, got 'Float'");
    CHECK_THROWS_MSG(b.asInt("flag"), "flag expected Integer, got 'Bool'");
    CHECK_THROWS_MSG(s.asFloat("ratio"), "ratio expected a number, got 'String'");
    CHECK_THROWS_MSG(b.asFloat("ratio"), "ratio expected a number, got 'Bool'");
    CHECK_THROWS_MSG(i.asBool("on"), "on expected Bool, got 'Integer'");
    CHECK_THROWS_MSG(by.asStringRef("text"), "text expected String, got 'Bytes'");
    // Peek-and-wrap: the throwing forms name the caller, the try forms return nullopt.
    CHECK_THROWS_MSG(i.asBoolV("x"), "x expected Bool, got 'Integer'");
    CHECK_THROWS_MSG(f.asInteger("x"), "x expected Integer, got 'Float'");
    CHECK_THROWS_MSG(i.asFloatV("x"), "x expected Float, got 'Integer'");     // no Integer -> Float here
    CHECK_THROWS_MSG(by.asString("x"), "x expected String, got 'Bytes'");
    CHECK_THROWS_MSG(s.asBytes("x"), "x expected Bytes, got 'String'");
    CHECK_THROWS_MSG(st.asList("x"), "x expected List, got 'Set'");
    CHECK_THROWS_MSG(l.asDict("x"), "x expected Dict, got 'List'");
    CHECK_THROWS_MSG(l.asSet(), "value expected Set, got 'List'");
    CHECK(i.tryInteger() && !f.tryInteger() && f.tryFloatV() && !i.tryFloatV());
    CHECK(b.tryBoolV() && !i.tryBoolV() && s.tryString() && !by.tryString());
    CHECK(by.tryBytes() && !s.tryBytes() && l.tryList() && !st.tryList());
    CHECK(d.tryDict() && !l.tryDict() && st.trySet() && !d.trySet());
    CHECK(l.tryList()->handle() == l.handle());                      // a view, not a copy
    // The wrapping constructors check the kind with their own label.
    CHECK_THROWS_MSG(List(vm, i.handle()), "List expected List, got 'Integer'");
    CHECK_THROWS_MSG(Dict(vm, l.handle()), "Dict expected Dict, got 'List'");
    CHECK_THROWS_MSG(Set(vm, l.handle()), "Set expected Set, got 'List'");
    CHECK_THROWS_MSG(String(vm, i.handle()), "String expected String, got 'Integer'");
    CHECK_THROWS_MSG(Bytes(vm, s.handle()), "Bytes expected Bytes, got 'String'");
    CHECK_THROWS_MSG(Integer(vm, f.handle()), "Integer expected Integer, got 'Float'");
    CHECK_THROWS_MSG(Float(vm, i.handle()), "Float expected Float, got 'Integer'");
    CHECK_THROWS_MSG(Bool(vm, i.handle()), "Bool expected Bool, got 'Integer'");
    CHECK_THROWS_MSG(List(vm, i.handle(), "rows"), "rows expected List, got 'Integer'");
    // A stale handle is detected by any read.
    Handle gone = vm.makeFloat(9.5);
    vm.collectGarbage();
    CHECK_THROWS_MSG(Value(vm, gone).kind(), "dangling handle (stale generation)");
    CHECK_THROWS_MSG(Float(vm, gone), "dangling handle (stale generation)");
}

void universalReads() {
    KiritoVM vm;
    RootScope rs(vm);
    // len: every type with a length; the others throw.
    CHECK(Value(vm, "héllo").len() == 5);                            // code points
    CHECK(Value(vm, rs.add(vm.runSource("{1: 2, 3: 4}\n"))).len() == 2);
    CHECK(Value(vm, rs.add(vm.runSource("Bytes([1, 2, 3])\n"))).len() == 3);
    CHECK_THROWS_MSG(Value(vm, 5).len(), "type 'Integer' has no length");
    // items: list elements, code points of a String, keys of a Dict, Set elements.
    auto strs = [](const std::vector<Value>& vs) {
        std::string out;
        for (const Value& x : vs) out += x.str() + ",";
        return out;
    };
    CHECK(strs(Value(vm, "aé").items()) == "a,é,");
    CHECK(strs(Value(vm, rs.add(vm.runSource("{\"k\": 1, \"j\": 2}\n"))).items()) == "k,j,");
    CHECK(strs(Value(vm, rs.add(vm.runSource("Set([3, 1])\n"))).items()) == "3,1,");
    CHECK(Value(vm, "").items().empty());
    CHECK_THROWS_MSG(Value(vm, 5).items(), "type 'Integer' is not iterable");
    // The elements of items() are rooted: fresh 1-character Strings survive a collection at every allocation.
    vm.setGcThreshold(1);
    std::vector<Value> chars = Value(vm, "xyz").items();
    for (int k = 0; k < 10; ++k) Value(vm, 0.5 + k);
    CHECK(strs(chars) == "x,y,z,");
    // Bytes iterate to fresh Integers (above the interned range here), rooted the same way.
    std::vector<Value> octets = Value(vm, Bytes(vm, std::string("\xc8\xc9\xff", 3))).items();
    for (int k = 0; k < 10; ++k) Value(vm, std::string(64, 'x'));
    CHECK(octets.size() == 3 && octets[0].asInt() == 200 && octets[2].asInt() == 255);
    vm.setGcThreshold(100000);
    // at: any indexable value, negatives from the end.
    Value list(vm, rs.add(vm.runSource("[10, 20, 30]\n")));
    CHECK(list.at(0).asInt() == 10 && list.at(-1).asInt() == 30);
    CHECK(Value(vm, "abc").at(-1).asStringRef() == "c");
    CHECK_THROWS_MSG(list.at(3), "List index 3 out of range for length 3");
    CHECK_THROWS_MSG(list.at(-4), "List index -4 out of range for length 3");
    CHECK_THROWS_MSG(Value(vm, "abc").at(3), "String index 3 out of range for length 3");
    CHECK_THROWS_MSG(Value(vm, 5).at(0), "type 'Integer' is not indexable");
    // Dict shortcuts on the base, and their errors on another kind.
    Value d(vm, rs.add(vm.runSource("{\"k\": 1}\n")));
    CHECK(d.has("k") && !d.has("z"));
    CHECK(d.get("k").asInt() == 1);
    CHECK_THROWS_MSG(d.get("z"), "Dict has no key 'z'");
    CHECK(d.get("z", Value(vm, 9)).asInt() == 9);
    CHECK(d.pairs().size() == 1 && d.pairs()[0].first.asStringRef() == "k");
    CHECK_THROWS_MSG(list.has("k"), "has expected Dict, got 'List'");
    CHECK_THROWS_MSG(list.get("k"), "get expected Dict, got 'List'");
    CHECK_THROWS_MSG(list.get("k", Value(vm, 1)), "get expected Dict, got 'List'");
    CHECK_THROWS_MSG(list.pairs(), "pairs expected Dict, got 'List'");
    // contains is Kirito's `in`.
    CHECK(list.contains(Value(vm, 20)) && !list.contains(Value(vm, 21)));
    CHECK(Value(vm, "hello").contains(Value(vm, "ell")));
    CHECK(d.contains(Value(vm, "k")));
    CHECK_THROWS_MSG(Value(vm, 5).contains(Value(vm, 5)), "type 'Integer' does not support 'in'");
    // hash: equal values hash alike; unhashable types throw.
    CHECK(Value(vm, "same").hash() == Value(vm, std::string("same")).hash());
    CHECK(Value(vm, 300).hash() == Value(vm, 300).hash());
    CHECK_THROWS_MSG(list.hash(), "unhashable type 'List'");
    CHECK_THROWS_MSG(d.hash(), "unhashable type 'Dict'");
}

void operatorsAtTheLimits() {
    KiritoVM vm;
    CHECK_THROWS_MSG(Value(vm, kMax) + Value(vm, 1),
                     "integer overflow: 9223372036854775807 + 1 is out of the Integer range");
    CHECK_THROWS_MSG(Value(vm, kMin) - Value(vm, 1), "integer overflow: -9223372036854775808 - 1");
    CHECK_THROWS_MSG(Value(vm, kMax) * Value(vm, 2), "integer overflow: 9223372036854775807 * 2");
    CHECK_THROWS_MSG(-Value(vm, kMin), "integer overflow: -(-9223372036854775808)");
    CHECK_THROWS_MSG(Value(vm, kMin).floordiv(Value(vm, -1)), "integer overflow: -9223372036854775808 // -1");
    CHECK_THROWS_MSG(Value(vm, 2).pow(Value(vm, 63)), "integer overflow: 2 ** 63");
    CHECK(Value(vm, 2).pow(Value(vm, 62)).asInt() == 4611686018427387904LL);
    CHECK(Value(vm, kMin) % Value(vm, -1) == Value(vm, 0));
    CHECK(Value(vm, kMin + 1) - Value(vm, 1) == Value(vm, kMin));
    CHECK_THROWS_MSG(Value(vm, 1) / Value(vm, 0), "division by zero");
    CHECK_THROWS_MSG(Value(vm, 1).floordiv(Value(vm, 0)), "integer division by zero");
    CHECK_THROWS_MSG(Value(vm, 1) % Value(vm, 0), "integer modulo by zero");
    CHECK_THROWS_MSG(Value(vm, 1.0) % Value(vm, 0.0), "float modulo by zero");
    CHECK((Value(vm, 7) / Value(vm, 2)).asFloat() == 3.5);           // true division
    CHECK(Value(vm, -7).floordiv(Value(vm, 2)).asInt() == -4);        // toward negative infinity
    CHECK((Value(vm, -7) % Value(vm, 2)).asInt() == 1);
    // == is exact; NaN is unequal to itself; == never throws across types; ordering does.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(Value(vm, nan) != Value(vm, nan));
    CHECK(!(Value(vm, 0.1) + Value(vm, 0.2) == Value(vm, 0.3)));
    CHECK(!(Value(vm, 1) == Value(vm, "1")) && Value(vm, 1) != Value(vm, "1"));
    CHECK(!(Value(vm, true) == Value(vm, 1)));                        // Bool is not an Integer
    CHECK(Value(vm, 1) < Value(vm, 1.5) && Value(vm, 2) >= Value(vm, 2) && Value(vm, "a") < Value(vm, "b"));
    CHECK_THROWS_MSG(Value(vm, 1) < Value(vm, "a"),
                     "type 'Integer' does not support the binary operator '<' with 'String'");
    // Operator results are rooted: they survive a collection at every allocation.
    vm.setGcThreshold(1);
    Value sum = Value(vm, "abc") + Value(vm, "def");
    Value neg = -Value(vm, 1.25);
    for (int k = 0; k < 10; ++k) Value(vm, 0.5 + k);
    CHECK(sum.asStringRef() == "abcdef" && neg.asFloat() == -1.25);
}

// The C++ operators promise the result of the same expression written in Kirito: each is checked against
// runSource of that spelling (the stringified results must be identical, errors included). Moved here from the
// former test_value_ops.cpp, whose other checks this file already made (emptyValue, scalarWrappers, stringAndBytes,
// universalReads, kindTestsAndReads, argsView).
void operatorsMatchTheirKiritoSpelling() {
    KiritoVM vm;
    const auto same = [&](const char* expr, const Value& got) {
        return vm.stringify(got) == vm.stringify(vm.runSource(expr));
    };
    CHECK(same("2 + 3", Value(vm, 2) + Value(vm, 3)));
    CHECK(same("10 - 4", Value(vm, 10) - Value(vm, 4)));
    CHECK(same("6 * 7", Value(vm, 6) * Value(vm, 7)));
    CHECK(same("1 / 2", Value(vm, 1) / Value(vm, 2)));
    CHECK(same("7 // 2", Value(vm, 7).floordiv(Value(vm, 2))));
    CHECK(same("-7 // 2", Value(vm, -7).floordiv(Value(vm, 2))));
    CHECK(same("7 % 3", Value(vm, 7) % Value(vm, 3)));
    CHECK(same("-7 % 3", Value(vm, -7) % Value(vm, 3)));
    CHECK(same("7 % -3", Value(vm, 7) % Value(vm, -3)));
    CHECK(same("-7.5 % 2", Value(vm, -7.5) % Value(vm, 2)));
    CHECK(same("2 ** 10", Value(vm, 2).pow(Value(vm, 10))));
    CHECK(same("2 ** -1", Value(vm, 2).pow(Value(vm, -1))));
    CHECK(same("0 ** 0", Value(vm, 0).pow(Value(vm, 0))));
    CHECK(same("-5", -Value(vm, 5)));
    CHECK(same("-(-0.0)", -Value(vm, -0.0)));
    CHECK(same("1.5 + 2.5", Value(vm, 1.5) + Value(vm, 2.5)));
    CHECK(same("1 + 0.5", Value(vm, 1) + Value(vm, 0.5)));
    CHECK(same("1.0 / 3.0", Value(vm, 1.0) / Value(vm, 3.0)));
    CHECK(same("\"a\" + \"b\"", Value(vm, "a") + Value(vm, "b")));
    CHECK(same("\"ab\" * 3", Value(vm, "ab") * Value(vm, 3)));
    CHECK(same("\"ab\" * 0", Value(vm, "ab") * Value(vm, 0)));
    CHECK(same("[1, 2] + [3]", List(vm, {1, 2}) + List(vm, {3})));
    CHECK(same("[0] * 3", List(vm, {0}) * Value(vm, 3)));
    CHECK(same("Set([1, 2, 3]) - Set([2])", Set(vm, {1, 2, 3}) - Set(vm, {2})));
    // A failing operator throws the message the Kirito spelling throws.
    const auto errorOf = [](const auto& fn) -> std::string {
        try { fn(); } catch (const KiritoError& e) { return e.what(); }
        return "no error";
    };
    const auto sameError = [&](const char* expr, const auto& fn) {
        const std::string cpp = errorOf(fn);
        return cpp != "no error" && cpp == errorOf([&] { (void)vm.runSource(expr); });
    };
    CHECK(sameError("9223372036854775807 + 1", [&] { (void)(Value(vm, kMax) + Value(vm, 1)); }));
    CHECK(sameError("var z = 0\n1 / z", [&] { (void)(Value(vm, 1) / Value(vm, 0)); }));
    CHECK(sameError("var z = 0\n1 % z", [&] { (void)(Value(vm, 1) % Value(vm, 0)); }));
    CHECK(sameError("var z = 0\n1 // z", [&] { (void)Value(vm, 1).floordiv(Value(vm, 0)); }));
    CHECK(sameError("1 - \"a\"", [&] { (void)(Value(vm, 1) - Value(vm, "a")); }));
    CHECK(sameError("-\"a\"", [&] { (void)(-Value(vm, "a")); }));
    CHECK(sameError("1 < \"a\"", [&] { (void)(Value(vm, 1) < Value(vm, "a")); }));
    // The comparisons not checked in operatorsAtTheLimits, and `==` across kinds never throwing.
    CHECK(Value(vm, 3) > Value(vm, 2) && !(Value(vm, 2) > Value(vm, 2)));
    CHECK(Value(vm, 2) <= Value(vm, 2) && !(Value(vm, 3) <= Value(vm, 2)));
    CHECK(!(Value(vm, 1) < Value(vm, 1)) && !(Value(vm, 1) >= Value(vm, 2)));
    CHECK(Value(vm, 2) != Value(vm, 3) && !(Value(vm, 2) != Value(vm, 2)));
    CHECK(Value(vm, 1) == Value(vm, 1.0));                            // Integer 1 equals Float 1.0, as in Kirito
    // equals / hash of containers.
    CHECK(List(vm, {1, 2}).equals(List(vm, {1, 2})) && !List(vm, {1, 2}).equals(List(vm, {2, 1})));
    CHECK(Value(vm, 1).equals(Value(vm, 1)) && !Value(vm, 1).equals(Value(vm, 2)));
    CHECK_THROWS_MSG(Set(vm, {1, 2}).hash(), "unhashable type 'Set'");
    // Integer::compare's int64_t and Value overloads; a module's attributes through getAttr.
    Integer five(vm, 5);
    CHECK(five.compare(static_cast<int64_t>(5)) && !five.compare(static_cast<int64_t>(6)));
    CHECK(five.compare(Value(vm, 5.0)) && five.compare(5.0 + 1e-12) && !five.compare(6.0));
    CHECK(five.compare(6.0, 1.0, 2.0));                              // abstol swallows the gap
    Value math = Value::adopting(vm, vm.runSource("import(\"math\")"));
    CHECK(math.getAttr("pi").asFloat() == 3.141592653589793);
    CHECK_THROWS_MSG(math.getAttr("nosuch"), "nosuch");
}

void callAndAttributes() {
    KiritoVM vm;
    RootScope rs(vm);
    Value add(vm, rs.add(vm.runSource("Function(a, b = 10): return a + b\n")));
    CHECK(add.call({1, 2}).asInt() == 3);
    CHECK(add.call({1}).asInt() == 11);                               // the default fills in
    CHECK_THROWS_MSG(add.call({}), "missing required argument 'a'");
    CHECK_THROWS_MSG(add.call({1, 2, 3}), "takes at most 2 positional argument(s) but 3 given");
    std::vector<Handle> raw{vm.makeInt(4), vm.makeInt(5)};
    CHECK(add.call(std::span<const Handle>(raw)).asInt() == 9);
    // call() initializer list: mixed C++ values, materialised and rooted inside.
    Value join(vm, rs.add(vm.runSource("Function(a, b, c, d, e, f): return String([a, b, c, d, e, f])\n")));
    CHECK(join.call({1, "a", 2.5, true, nullptr, Value(vm, "v")}).str() == "[1, 'a', 2.5, True, None, 'v']");
    CHECK_THROWS_MSG(Value(vm, 5).call({}), "type 'Integer' is not callable");
    // getAttr / setAttr on an instance, and on types that refuse.
    Value cls(vm, rs.add(vm.runSource("class P:\n    var _init_ = Function(self): self.x = 1\nP\n")));
    Value p = cls.call({});
    CHECK(p.getAttr("x").asInt() == 1);
    p.setAttr("x", Value(vm, 2));
    p.setAttr("y", Value(vm, "new"));
    CHECK(p.getAttr("x").asInt() == 2 && p.getAttr("y").asStringRef() == "new");
    CHECK_THROWS_MSG(p.getAttr("missing"), "missing");
    CHECK_THROWS_MSG(Value(vm, 5).getAttr("nope"), "type 'Integer' has no attribute 'nope'");
    CHECK_THROWS_MSG(Value(vm, 5).setAttr("nope", Value(vm, 1)), "type 'Integer' has no attribute 'nope'");
    // A bound method from getAttr is rooted while the Value lives.
    vm.setGcThreshold(1);
    Value upper = Value(vm, "abc").getAttr("upper");
    for (int k = 0; k < 10; ++k) Value(vm, 0.5 + k);
    CHECK(upper.call({}).asStringRef() == "ABC");
    vm.setGcThreshold(100000);
    // A Kirito throw out of call() reaches C++ as a KiritoThrow, not as a KiritoError.
    Value thrower(vm, rs.add(vm.runSource("Function(): throw [1, 2]\n")));
    bool sawThrow = false;
    try {
        thrower.call({});
    } catch (const KiritoError&) {
    } catch (const KiritoThrow& t) {
        sawThrow = vm.stringify(t.value) == "[1, 2]" && std::string(t.what()) == "Kirito value thrown";
    }
    CHECK(sawThrow);
}

void scalarWrappers() {
    KiritoVM vm;
    // Bool: interned, explicit conversion only.
    Bool t(vm, true), f(vm, false);
    CHECK(t.value() && !f.value() && t.handle() == vm.makeBool(true));
    CHECK(static_cast<bool>(t) && !f);
    CHECK(Bool(vm, vm.makeBool(false)).value() == false);
    // Integer: every integral constructor, implicit int64_t, tolerant compare.
    CHECK(Integer(vm, 5).value() == 5 && Integer(vm, 5L).value() == 5 && Integer(vm, 5LL).value() == 5);
    CHECK(Integer(vm, 5u).value() == 5 && Integer(vm, 5UL).value() == 5 && Integer(vm, 5ULL).value() == 5);
    int64_t raw = Integer(vm, kMin);
    CHECK(raw == kMin);
    Integer big(vm, 1000000000);
    CHECK(big.compare(1000000001) && !big.compare(1000001000));      // reltol 1e-9
    CHECK(big.compare(1000001000, 1e-6));
    CHECK(Integer(vm, 0).compare(0.5, 1e-9, 0.5) && !Integer(vm, 0).compare(0.6, 1e-9, 0.5));
    CHECK(big.compare(Value(vm, 1000000000.5)) && big.compare(Value(vm, 1000000000)));
    CHECK_THROWS_MSG(big.compare(Value(vm, "x")), "compare expected a number, got 'String'");
    CHECK(Integer(vm, kMax).compare(Integer(vm, kMax)));
    // Float: float and double constructors, implicit double, compare's IEEE corners.
    CHECK(Float(vm, 0.5f).value() == 0.5);
    double d = Float(vm, -0.0);
    CHECK(d == 0.0 && std::signbit(d));
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(Float(vm, inf).compare(inf) && !Float(vm, inf).compare(-inf));
    CHECK(!Float(vm, nan).compare(nan) && !Float(vm, 1.0).compare(nan, 1.0, 1e300));
    CHECK(Float(vm, 0.1 + 0.2).compare(Value(vm, 0.3)) && !(Float(vm, 0.1 + 0.2) == Value(vm, 0.3)));
    CHECK(Float(vm, 2.0).compare(2) && Float(vm, 1e-12).compare(0, 1e-9, 1e-11));
    CHECK_THROWS_MSG(Float(vm, 1.0).compare(Value::None(vm)), "compare expected a number, got 'None'");
}

void stringAndBytes() {
    KiritoVM vm;
    String s(vm, "café日");
    CHECK(s.utf8().size() == 8 && s.size() == 5 && s.value() == s.utf8());
    CHECK(s[0] == "c" && s[3] == "é" && s[-1] == "日" && s[-5] == "c");
    CHECK_THROWS_MSG(s[5], "String index 5 out of range for length 5");
    CHECK_THROWS_MSG(s[-6], "String index -6 out of range for length 5");
    CHECK_THROWS_MSG(String(vm, "")[0], "String index 0 out of range for length 0");
    CHECK(s.contains("fé") && s.contains("") && !s.contains("x"));
    CHECK(s.startsWith("ca") && s.startsWith("") && !s.startsWith("café日!"));
    CHECK(s.endsWith("日") && s.endsWith("") && !s.endsWith("x"));
    CHECK((s + String(vm, "!")) == "café日!");
    CHECK((String(vm, "a") + Value(vm, "b")).asStringRef() == "ab");  // the base operator for mixed operands
    CHECK(s != "cafe" && !(s == "café"));
    std::string_view view = s;
    CHECK(view == "café日");
    CHECK(String(vm, "x") == Value(vm, "x"));                        // the base == still visible
    // An embedded NUL is one character, not an end of string.
    String nul(vm, std::string("a\0b", 3));
    CHECK(nul.size() == 3 && nul[1].utf8() == std::string(1, '\0') && nul != "a");
    // Bytes: raw bytes 0..255, byte indexing, NUL and high bytes intact.
    const std::string blob("\x00\x7f\x80\xff", 4);
    Bytes b(vm, blob);
    CHECK(b.size() == 4 && b.data() == blob && !b.empty());
    CHECK(b[0] == 0 && b[1] == 127 && b[2] == 128 && b[3] == 255 && b[-1] == 255 && b[-4] == 0);
    CHECK_THROWS_MSG(b[4], "Bytes index 4 out of range for length 4");
    CHECK_THROWS_MSG(b[-5], "Bytes index -5 out of range for length 4");
    CHECK(Bytes(vm, std::string_view("")).empty());
    CHECK(Bytes(vm, std::string("xy")).size() == 2);
    CHECK(Value(vm, b.handle()).isBytes() && b.typeName() == "Bytes");
    CHECK(vm.stringify(b) == "b'\\x00\\x7f\\x80\\xff'");
}

void listWrapper() {
    KiritoVM vm;
    List xs(vm, {10, "a", 2.5});
    CHECK(xs.size() == 3 && !xs.empty());
    CHECK(xs[0].asInt() == 10 && xs[-1].asFloat() == 2.5 && xs[-3].asInt() == 10);
    CHECK_THROWS_MSG(xs[3], "List index 3 out of range for length 3");
    CHECK_THROWS_MSG(xs[-4], "List index -4 out of range for length 3");
    xs.set(-1, Value(vm, "last"));
    xs.set(0, Value(vm, 11));
    CHECK(xs[2].asStringRef() == "last" && xs[0].asInt() == 11);
    CHECK_THROWS_MSG(xs.set(3, Value(vm, 1)), "List index 3 out of range for length 3");
    CHECK_THROWS_MSG(xs.set(-4, Value(vm, 1)), "List index -4 out of range for length 3");
    // push: a Value, a Handle, a C++ primitive; chainable.
    xs.push(Value(vm, 1)).push(vm.makeInt(2)).push(3.5).push("s");
    CHECK(xs.size() == 7 && xs[-1].asStringRef() == "s");
    CHECK(xs.contains(Value(vm, 3.5)) && !xs.contains(Value(vm, 99)));
    // pop: the last element, rooted for the caller; an empty list throws.
    vm.setGcThreshold(1);
    List tmp(vm);
    tmp.push(Value(vm, std::string(100, 'p')));
    Value popped = tmp.pop();
    for (int k = 0; k < 10; ++k) Value(vm, 0.5 + k);
    CHECK(popped.asStringRef().size() == 100);
    CHECK_THROWS_MSG(tmp.pop(), "pop from empty list");
    vm.setGcThreshold(100000);
    // range-for and clear.
    int64_t total = 0;
    for (Value e : List(vm, {1, 2, 3})) total += e.asInt();
    CHECK(total == 6);
    xs.clear();
    CHECK(xs.empty() && xs.size() == 0);
    for (Value e : xs) { (void)e; CHECK(false); }
    // List(vm, vector<Handle>) and the empty initializer list.
    std::vector<Handle> hs{vm.makeInt(1), vm.makeInt(2)};
    CHECK(List(vm, hs).size() == 2 && List(vm, std::vector<Handle>{}).empty());
    // A wrapper over a list Kirito holds sees Kirito's changes.
    List shared(vm, {1});
    vm.registerGlobal("shared", shared);
    vm.runSource("shared.append(2)\n");
    CHECK(shared.size() == 2 && shared[1].asInt() == 2);
    // contains runs a user _eq_.
    Value cls(vm, vm.runSource("class Any:\n    var _eq_ = Function(self, o): return True\nAny\n"));
    vm.registerGlobal("Any", cls);
    List withAny(vm, {Value(vm, vm.runSource("Any()\n"))});
    CHECK(withAny.contains(Value(vm, 12345)));
}

void dictWrapper() {
    KiritoVM vm;
    Dict d(vm, {{"x", 1}, {"y", 2}, {3, "three"}});
    CHECK(d.size() == 3 && !d.empty());
    CHECK(d["x"].asInt() == 1 && d[Value(vm, 3)].asStringRef() == "three");
    CHECK_THROWS_MSG(d["zz"], "Dict has no key 'zz'");
    CHECK_THROWS_MSG(d[Value(vm, 4)], "Dict has no key '4'");
    CHECK(d.get("zz", Value(vm, 0)).asInt() == 0 && d.get(Value(vm, 3), Value(vm, 0)).asStringRef() == "three");
    CHECK(d.tryGet("x").has_value() && !d.tryGet("zz").has_value() && !d.tryGet(Value(vm, 4)).has_value());
    // Every set overload; set overwrites, keeps the first insertion position.
    d.set(Value(vm, "a"), Value(vm, 1))
        .set("b", Value(vm, 2))
        .set("c", vm.makeInt(3))
        .set("d", 4.5)
        .set(5, "five")
        .set(vm.makeInt(6), vm.makeInt(60))
        .set(vm.makeInt(7), Value(vm, 70));
    d.set("x", 100);
    CHECK(d.size() == 10 && d["x"].asInt() == 100 && d["d"].asFloat() == 4.5);
    CHECK(d[Value(vm, 5)].asStringRef() == "five" && d[Value(vm, 6)].asInt() == 60 && d[Value(vm, 7)].asInt() == 70);
    CHECK(d.keys()[0].asStringRef() == "x" && d.values()[0].asInt() == 100);
    CHECK(d.contains("a") && d.has("b") && d.contains(Value(vm, 5)) && d.has(Value(vm, 6)) && !d.contains("q"));
    // Equal keys of different C++ origin find each other; 1 and 1.0 are one key, as in Kirito.
    Dict nums(vm);
    nums.set(1, "int");
    CHECK(nums.contains(Value(vm, 1.0)));
    // remove, clear, keys/values/pairs in insertion order.
    CHECK(d.remove("a") && !d.remove("a") && d.remove(Value(vm, 5)) && !d.remove(Value(vm, 55)));
    CHECK(d.size() == 8);
    std::string order;
    for (auto [k, v] : d) order += k.str() + "=" + v.str() + ";";
    CHECK(order == "x=100;y=2;3=three;b=2;c=3;d=4.5;6=60;7=70;");
    CHECK(d.pairs().size() == 8 && d.pairs()[2].second.asStringRef() == "three");
    // The range-for walks a snapshot: changing the dict inside the loop is safe.
    int seen = 0;
    for (auto [k, v] : d) {
        (void)v;
        d.remove(k);
        ++seen;
    }
    CHECK(seen == 8 && d.empty());
    d.set("k", 1);
    d.clear();
    CHECK(d.empty() && d.keys().empty() && d.values().empty() && d.pairs().empty());
    // Keys must be hashable and not NaN; a failed set leaves the dict unchanged.
    List key(vm, {1});
    CHECK_THROWS_MSG(d.set(key, Value(vm, 1)), "unhashable type 'List'");
    CHECK_THROWS_MSG(d.set(std::numeric_limits<double>::quiet_NaN(), 1),
                     "NaN cannot be used as a Dict or Set key (it is never equal to itself)");
    CHECK_THROWS_MSG(Dict(vm, {{List(vm), 1}}), "unhashable type 'List'");
    CHECK(d.empty());
    // A lookup with an unhashable key throws too.
    CHECK_THROWS_MSG(d.contains(key), "unhashable type 'List'");
}

void setWrapper() {
    KiritoVM vm;
    Set s(vm, {1, 2, "x"});
    CHECK(s.size() == 3);
    s.add(2).add(Value(vm, 3)).add(vm.makeInt(4)).add("y");
    CHECK(s.size() == 6);
    CHECK(s.contains(Value(vm, 3)) && s.contains(4) && s.contains("y") && !s.contains(99));
    s.discard(Value(vm, 99));                                         // absent: silent
    s.discard(Value(vm, 1));
    CHECK(s.size() == 5 && !s.contains(1));
    std::string order;
    for (Value e : s) order += e.str() + ",";
    CHECK(order == "2,x,3,4,y,");
    CHECK(s.items().size() == 5 && s.items()[0].asInt() == 2);
    CHECK_THROWS_MSG(s.add(List(vm)), "unhashable type 'List'");
    CHECK_THROWS_MSG(s.add(std::numeric_limits<double>::quiet_NaN()), "NaN cannot be used as a Dict or Set key");
    CHECK_THROWS_MSG(Set(vm, {Dict(vm)}), "unhashable type 'Dict'");
    s.clear();
    CHECK(s.empty() && s.items().empty());
    // Set algebra through the base operator.
    Value diff = Set(vm, {1, 2, 3}) - Set(vm, {2});
    CHECK(diff.isSet() && diff.asSet().size() == 2 && !diff.asSet().contains(2));
    CHECK(Set(vm, {1}) < Set(vm, {1, 2}) && !(Set(vm, {1, 2}) < Set(vm, {1, 2})));
}

// What the former test_value_containers.cpp and test_cppref_deep.cpp checked beyond listWrapper, dictWrapper,
// setWrapper, kindTestsAndReads, scalarWrappers and wrappersUnderGcPressure: the string_view subscript of a Dict, a
// Set initializer with duplicates, Dict::at with a String key, set(Handle, Handle), and equals on cyclic lists.
void containerOverloadsAndCycles() {
    KiritoVM vm;
    Dict d(vm, {{"a", 1}, {"b", 2}});
    CHECK(d[std::string_view("b")].asInt() == 2 && d.at(Value(vm, "a")).asInt() == 1);
    CHECK_THROWS_MSG(d[std::string_view("zz")], "Dict has no key 'zz'");
    CHECK_THROWS_MSG(d.at(Value(vm, "missing")), "Dict has no key 'missing'");
    d.set(vm.makeInt(7), vm.makeString("x")).set(vm.makeInt(8), Value(vm, "y"));
    CHECK(d.at(Value(vm, 7)).asStringRef() == "x" && d.at(Value(vm, 8)).asStringRef() == "y");
    CHECK(d.tryGet(Value(vm, 7)).has_value() && !d.tryGet(Value(vm, 99)).has_value());
    Set s(vm, {1, 2, 2, 3, 1});                                     // duplicates collapse, first order kept
    CHECK(s.size() == 3 && s.str() == "{1, 2, 3}");
    s.add(1);
    CHECK(s.size() == 3);
    // equals on a cyclic list terminates: itself by identity, another cycle by the comparison depth guard.
    Value a = Value::adopting(vm, vm.runSource("var a = []\na.append(a)\na"));
    Value b = Value::adopting(vm, vm.runSource("var b = []\nb.append(b)\nb"));
    CHECK(a.equals(a) && a == a);
    CHECK_THROWS_MSG(a.equals(b), "maximum comparison recursion depth exceeded");
}

void argsView() {
    KiritoVM vm;
    std::vector<Handle> raw{vm.makeInt(1), vm.makeString("two")};
    Args a(vm, raw, "demo");
    CHECK(a.size() == 2 && !a.empty());
    CHECK(a[0].asInt() == 1 && a.at(1).asStringRef() == "two");
    CHECK_THROWS_MSG(a.at(2), "demo missing argument 3");
    CHECK(a.opt(1, Value(vm, 0)).asStringRef() == "two" && a.opt(5, Value(vm, 7)).asInt() == 7);
    a.require(2);
    a.require(0);
    CHECK_THROWS_MSG(a.require(3), "demo() takes at least 3 positional argument(s) but 2 given");
    CHECK(a.raw().size() == 2 && a.raw()[0] == raw[0]);
    Args noArgs(vm, {});
    CHECK(noArgs.empty() && noArgs.size() == 0);
    CHECK_THROWS_MSG(noArgs.at(0), "function missing argument 1");     // the default label
    CHECK_THROWS_MSG(noArgs.require(1), "function() takes at least 1 positional argument(s) but 0 given");
    CHECK_THROWS_MSG(a.at(1).asInt("count"), "count expected Integer, got 'String'");
    // The view over a real call's arguments, as a native function sees them from Kirito (moved from the former
    // test_value_extra.cpp, whose other checks kindTestsAndReads and universalReads make).
    vm.registerGlobal("probe", vm.alloc(std::make_unique<NativeFunction>(
        "probe", [](KiritoVM& kv, std::span<const Handle> given) -> Handle {
            Args args(kv, given, "probe");
            std::string out = "size=" + std::to_string(args.size()) + " empty=" + (args.empty() ? "1" : "0");
            if (!args.empty()) out += " first=" + std::to_string(args.at(0).asInt("first"));
            out += " opt=" + std::to_string(args.opt(1, Value(kv, 99)).asInt("opt"));
            return kv.makeString(out);
        })));
    CHECK(vm.stringify(vm.runSource("probe()")) == "size=0 empty=1 opt=99");
    CHECK(vm.stringify(vm.runSource("probe(7)")) == "size=1 empty=0 first=7 opt=99");
    CHECK(vm.stringify(vm.runSource("probe(7, 8)")) == "size=2 empty=0 first=7 opt=8");
    CHECK_THROWS_MSG(vm.runSource("probe(\"x\")"), "first expected Integer, got 'String'");
}

// Containers built and filled one element at a time while every allocation collects: the wrappers' own pins
// and the barriered mutators keep everything alive, also for non-interned elements.
// A String holds UTF-8, so every public way of making one from C++ bytes checks them: makeString, Value(vm, text),
// String(vm, text), a string inside a List/Dict/Set initializer or a call's arguments, and a StrVal allocated
// directly. Bytes that are not UTF-8 throw "'utf-8' codec can't decode the bytes of a new String at byte <n>:
// invalid UTF-8 byte sequence", <n> being the first byte that starts no character, and nothing is allocated.
void stringsMustBeUtf8() {
    KiritoVM vm;
    const auto message = [](std::size_t at) {
        return "'utf-8' codec can't decode the bytes of a new String at byte " + std::to_string(at) +
               ": invalid UTF-8 byte sequence";
    };
    // Each kind of malformed sequence, at a known offset (the same cases as Bytes.decode's).
    const std::vector<std::pair<std::string, std::size_t>> bad = {
        {"\xff", 0},                       // a byte that never occurs in UTF-8
        {"ab\x80", 2},                     // a stray continuation byte
        {"x\xc3", 1},                      // cut short at the end
        {"\xc3(", 0},                      // a lead byte without its continuation
        {"\xc0\xaf", 0},                   // overlong ('/' in two bytes)
        {"\xe0\x80\xaf", 0},               // overlong in three bytes
        {"ok \xed\xa0\x80", 3},            // a UTF-16 surrogate (U+D800)
        {"\xf4\x90\x80\x80", 0},           // above U+10FFFF
        {"\xf8\x88\x80\x80\x80", 0},       // a five-byte form
        {std::string("a\0\xfe", 3), 2},    // after a NUL, which is valid
    };
    const std::size_t live = vm.liveCount();
    for (const auto& [bytes, at] : bad) {
        const std::string want = message(at);
        CHECK_THROWS_MSG(vm.makeString(bytes), want.c_str());
        CHECK_THROWS_MSG(Value(vm, bytes), want.c_str());
        CHECK_THROWS_MSG(Value(vm, std::string_view(bytes)), want.c_str());
        CHECK_THROWS_MSG(String(vm, bytes), want.c_str());
        CHECK_THROWS_MSG(vm.alloc(std::make_unique<StrVal>(bytes)), want.c_str());
        CHECK_THROWS_MSG(List(vm, {1, bytes}), want.c_str());
        CHECK_THROWS_MSG(Dict(vm, {{bytes, 1}}), want.c_str());
        CHECK_THROWS_MSG(Set(vm, {bytes}), want.c_str());
    }
    CHECK_THROWS_MSG(Value(vm, "\xc3"), message(0).c_str());           // const char* too
    vm.collectGarbage();
    CHECK(vm.liveCount() <= live);
    CHECK_THROWS_MSG(Value::adopting(vm, vm.runSource("len\n")).call({std::string("\xe2\x82")}), message(0).c_str());
    // Valid UTF-8 of every width, NUL included, is taken as it is.
    const std::string valid = std::string("a\0", 2) + "\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80\xf4\x8f\xbf\xbf";
    CHECK(Value(vm, valid).asStringRef() == valid);
    CHECK(String(vm, valid).size() == 6);
    CHECK(Value(vm, vm.makeString(valid)).asStringRef() == valid);
    // The VM stays usable after a refusal.
    CHECK(Value(vm, vm.runSource("len(\"\xc3\xa9\")\n")).asInt() == 1);
}

void wrappersUnderGcPressure() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    List xs(vm);
    Dict d(vm);
    Set s(vm);
    for (int i = 0; i < 300; ++i) {
        xs.push(Value(vm, "e" + std::to_string(i)));
        d.set("k" + std::to_string(i), Value(vm, 0.5 + i));
        s.add(Value(vm, 1000 + i));
    }
    vm.collectGarbage();
    CHECK(xs.size() == 300 && d.size() == 300 && s.size() == 300);
    CHECK(xs[299].asStringRef() == "e299" && d["k150"].asFloat() == 150.5 && s.contains(1299));
    Dict nested(vm, {{"list", xs}, {"inner", Dict(vm, {{"deep", std::string(50, 'z')}})}});
    for (int i = 0; i < 50; ++i) Value(vm, "churn" + std::to_string(i));
    CHECK(nested["inner"].get("deep").asStringRef() == std::string(50, 'z'));
    CHECK(nested["list"].asList().size() == 300);
}

// A typed wrapper carries the whole Value surface: a member it declares used to hide the Value overloads of the same
// name, so d.get("k") and d.at(0) on a Dict, and s.contains(Value) on a String, did not compile.
template <class W> concept HasOneArgumentGet = requires(const W& w) { w.get("k"); };
template <class W> concept HasIndexAt = requires(const W& w) { w.at(0); };
template <class W> concept HasValueContains = requires(const W& w, const Value& v) { w.contains(v); };
static_assert(HasOneArgumentGet<Dict> && HasIndexAt<Dict> && HasValueContains<String>);

void wrappersKeepTheValueSurface() {
    KiritoVM vm;
    Dict d(vm, {{"k", 1}, {0, "zero"}});
    CHECK(d.get("k").asInt() == 1);
    CHECK_THROWS_MSG(d.get("z"), "Dict has no key 'z'");
    CHECK(d.at(0).asStringRef() == "zero");                          // the Integer key 0
    CHECK(d.at(Value(vm, "k")).asInt() == 1);                         // Dict's own at(key)
    CHECK_THROWS_MSG(d.at(1), "Dict has no key '1'");                // the one message of a missing key
    // Every way of reading an absent key says the same thing, from the one place that words it.
    const auto errorText = [](const auto& fn) -> std::string {
        try { fn(); } catch (const KiritoError& e) { return e.what(); }
        return "no error";
    };
    const Value asValue = d;
    vm.registerGlobal("d", d);
    const std::string want = "Dict has no key '1'";
    CHECK(errorText([&] { (void)d.at(1); }) == want);
    CHECK(errorText([&] { (void)d.at(Value(vm, 1)); }) == want);
    CHECK(errorText([&] { (void)d[Value(vm, 1)]; }) == want);
    CHECK(errorText([&] { (void)asValue.at(1); }) == want);
    CHECK(errorText([&] { (void)vm.runSource("d[1]\n"); }) == want);
    CHECK(errorText([&] { (void)d["k2"]; }) == "Dict has no key 'k2'");
    CHECK(errorText([&] { (void)vm.runSource("d[\"k2\"]\n"); }) == "Dict has no key 'k2'");
    String s(vm, "kirito");
    CHECK(s.contains(Value(vm, "rit")) && !s.contains(Value(vm, "x")) && s.contains("ito"));
    CHECK(s.contains(String(vm, "kir")));
    CHECK_THROWS_MSG(s.contains(Value(vm, 1)), "requires a String, not 'Integer'");   // as `1 in "kirito"`
}

// The snapshots Set::items and Dict::keys/values/pairs hand out are rooted, as Value::items' are: they stay valid
// after the container is cleared and a collection reuses the slots (each used to be a view that then dangled).
void containerSnapshotsOutliveAClear() {
    KiritoVM vm;
    Set s(vm);
    Dict d(vm);
    for (int i = 0; i < 64; ++i) {
        s.add(Value(vm, "s" + std::to_string(i)));
        d.set("k" + std::to_string(i), Value(vm, "v" + std::to_string(i)));
    }
    const auto items = s.items();
    const auto keys = d.keys();
    const auto values = d.values();
    const auto pairs = d.pairs();
    s.clear();
    d.clear();
    vm.collectGarbage();
    vm.runSource("var churn = List(range(100000))\nchurn = None\n");
    vm.collectGarbage();
    CHECK(items.size() == 64 && items[0].asStringRef() == "s0" && items[63].asStringRef() == "s63");
    CHECK(keys[5].asStringRef() == "k5" && values[5].asStringRef() == "v5");
    CHECK(pairs[63].first.asStringRef() == "k63" && pairs[63].second.asStringRef() == "v63");
}

// A Handle handed to an initializer list straight from an allocating call has nothing rooting it, and the earlier
// elements' allocations collected it: List(vm, {"a", vm.makeString("b")}) and Dict(vm, {{"k", vm.makeString("v")}})
// held a dangling handle under a collection at every allocation. The constructors now root every Handle and Value
// of the list before making the first element.
void initializerListsRootTheFreshHandlesPassedIn() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    for (int round = 0; round < 20; ++round) {
        const std::string tag = "t" + std::to_string(round);
        List xs(vm, {"a", 1.5, vm.makeString(tag), std::string(40, 'x')});
        CHECK(xs[2].asStringRef() == tag && xs[0].asStringRef() == "a" && xs[3].asStringRef() == std::string(40, 'x'));
        Set s(vm, {"a", 2.5, vm.makeString(tag)});
        CHECK(s.size() == 3 && s.contains(Value(vm, tag)));
        Dict d(vm, {{"k", vm.makeString(tag)}, {"other", 1}});
        CHECK(d["k"].asStringRef() == tag && d["other"].asInt() == 1);
        Dict byKey(vm, {{"x", 0.25}, {vm.makeString(tag), "v"}});
        CHECK(byKey[tag].asStringRef() == "v");
        Value view(vm, vm.makeString(tag + "!"));                      // a view that does not pin
        List viaValue(vm, {3.5, view});
        CHECK(viaValue[1].asStringRef() == tag + "!");
    }
    RootScope rs(vm);
    Value concat = Value::adopting(vm, vm.runSource("Function(a, b, c): return a + b + c\n"));
    CHECK(concat.call({"a", "b", vm.makeString("c")}).asStringRef() == "abc");
    CHECK(concat.call({String(vm, "x"), "y", vm.makeString("z")}).asStringRef() == "xyz");
    // A Value of another VM is still refused, now before anything is made.
    KiritoVM other;
    Value foreign(other, "f");
    const std::size_t live = vm.liveCount();
    CHECK_THROWS_MSG(List(vm, {"a", foreign}), "a List, Dict, Set or call argument list: the Value belongs to another KiritoVM");
    CHECK_THROWS_MSG(Dict(vm, {{"k", foreign}}), "the Value belongs to another KiritoVM");
    CHECK_THROWS_MSG(Set(vm, {foreign}), "the Value belongs to another KiritoVM");
    CHECK_THROWS_MSG(concat.call({"a", "b", foreign}), "the Value belongs to another KiritoVM");
    CHECK(vm.liveCount() <= live);
}

// Value::at(i) makes the Integer key itself and hands it to getItem; a getItem that allocates before it reads the key
// (a native type's, here) found it collected under a collection at every allocation.
struct ReadsKeyLate : NativeClass<ReadsKeyLate> {
    static constexpr const char* kTypeName = "ReadsKeyLate";
    Handle getItem(KiritoVM& vm, std::span<const Handle> keys) override {
        RootScope rs(vm);
        Handle prefix = rs.add(vm.makeString("item "));
        for (int i = 0; i < 8; ++i) vm.makeFloat(i + 0.5);            // allocations the key has to survive
        return vm.makeString(Value(vm, prefix).asStringRef() + std::to_string(Value(vm, singleKey(*this, keys)).asInt()));
    }
};
void atRootsTheKeyItMakes() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    RootScope rs(vm);
    Value v(vm, rs.add(vm.alloc(std::make_unique<ReadsKeyLate>())));
    for (std::ptrdiff_t i : {std::ptrdiff_t{1000}, std::ptrdiff_t{-5000}, std::ptrdiff_t{7}, PTRDIFF_MAX})
        CHECK(v.at(i).asStringRef() == "item " + std::to_string(i));
}

// A range-for over a Dict or a Set walks a rooted snapshot: a body that clears the container and collects leaves the
// elements not yet reached valid (they were bare handles that dangled). Copies of an iterator share the snapshot.
// The range-for of a List walks the live list, bounded by its length at each step: a body that shortens the list
// (here through Kirito code) ends the loop instead of reading past the elements, and an element appended in the body
// is visited. It used to read on to the length the list had when the loop began.
void listRangeForStopsWhenTheListShrinks() {
    KiritoVM vm;
    Value shrink = Value::adopting(vm, vm.runSource("Function(xs): xs.clear()\n"));
    Value dropLast = Value::adopting(vm, vm.runSource("Function(xs): xs.pop()\n"));
    List xs(vm, {1000, 2000, 3000, 4000});
    std::vector<int64_t> seen;
    for (Value e : xs) {
        seen.push_back(e.asInt());
        if (seen.size() == 1) shrink.call({xs});
    }
    CHECK(seen == std::vector<int64_t>{1000} && xs.empty());
    List ys(vm, {1, 2, 3, 4, 5});
    seen.clear();
    for (Value e : ys) {                                // each step drops the last element: 1, 2, 3 are reached
        seen.push_back(e.asInt());
        dropLast.call({ys});
    }
    CHECK((seen == std::vector<int64_t>{1, 2, 3}) && ys.size() == 2);
    List zs(vm, {1});
    seen.clear();
    for (Value e : zs) {                                // appending: the new elements are visited, up to the stop
        seen.push_back(e.asInt());
        if (zs.size() < 4) zs.push(e.asInt() + 1);
    }
    CHECK((seen == std::vector<int64_t>{1, 2, 3, 4}));
    // Empty lists, and the iterator protocol: copies compare equal until one advances; the end is a sentinel.
    CHECK(!(List(vm).begin() != List(vm).end()));
    List three(vm, {7, 8, 9});
    auto it = three.begin();
    auto copy = it;
    CHECK(it != three.end() && !(it != copy));
    ++copy;
    CHECK(it != copy && (*it).asInt() == 7 && (*copy).asInt() == 8);
    ++copy;
    ++copy;
    CHECK(!(copy != three.end()) && !(three.end() != List::Iterator()));
    three.clear();
    CHECK(!(it != three.end()));                        // a live iterator past the new length is at the end
}

// Seeded random operations on the List, Dict and Set wrappers, every allocation collecting, checked step by step
// against std:: models (insertion order kept by a key vector). Every value is a fresh, non-interned String, passed in
// through each overload family (text, Value, one fresh raw Handle), so a missing root shows as a dangling handle or a
// wrong element.
void wrappersAgainstAModelUnderGc() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    std::mt19937_64 rng(20261222);
    const auto pick = [&rng](std::size_t n) { return static_cast<std::size_t>(rng() % n); };
    const auto text = [&](const char* prefix) { return std::string(prefix) + std::to_string(pick(24)); };
    List xs(vm);
    Dict d(vm);
    Set st(vm);
    std::vector<std::string> list;
    std::vector<std::string> keys;                       // the Dict's insertion order
    std::map<std::string, std::string> dict;
    std::vector<std::string> set;                        // the Set's insertion order
    const auto modelErase = [](std::vector<std::string>& v, const std::string& x) {
        v.erase(std::remove(v.begin(), v.end(), x), v.end());
    };
    for (int step = 0; step < 4000; ++step) {
        const std::string k = text("k"), v = text("v");
        switch (pick(12)) {
        case 0: xs.push(Value(vm, v)); list.push_back(v); break;
        case 1: xs.push(v); list.push_back(v); break;
        case 2: xs.push(vm.makeString(v)); list.push_back(v); break;
        case 3:
            if (!list.empty()) {
                const std::size_t i = pick(list.size());
                xs.set(static_cast<std::ptrdiff_t>(i) - static_cast<std::ptrdiff_t>(list.size()), String(vm, v));
                list[i] = v;
            } else {
                CHECK_THROWS_MSG(xs.pop(), "pop from empty list");
            }
            break;
        case 4:
            if (!list.empty()) { CHECK(xs.pop().asStringRef() == list.back()); list.pop_back(); }
            break;
        case 5: d.set(k, v); if (!dict.count(k)) keys.push_back(k); dict[k] = v; break;
        case 6: { const String key(vm, k); d.set(key, vm.makeString(v)); } if (!dict.count(k)) keys.push_back(k); dict[k] = v; break;
        case 7: CHECK(d.remove(k) == (dict.erase(k) == 1)); modelErase(keys, k); break;
        case 8:
            st.add(Value(vm, k));
            if (std::find(set.begin(), set.end(), k) == set.end()) set.push_back(k);
            break;
        case 9: st.add(vm.makeString(k)); if (std::find(set.begin(), set.end(), k) == set.end()) set.push_back(k); break;
        case 10: st.discard(String(vm, k)); modelErase(set, k); break;
        default:
            if (pick(40) == 0) { xs.clear(); list.clear(); d.clear(); dict.clear(); keys.clear(); }
            break;
        }
        // Reads, each through a different route.
        CHECK(xs.size() == list.size() && d.size() == dict.size() && st.size() == set.size());
        CHECK(xs.contains(Value(vm, v)) == (std::find(list.begin(), list.end(), v) != list.end()));
        CHECK(d.contains(k) == (dict.count(k) == 1) && st.contains(Value(vm, k)) == (std::find(set.begin(), set.end(), k) != set.end()));
        if (dict.count(k)) {
            CHECK(d[k].asStringRef() == dict[k] && d.at(String(vm, k)).asStringRef() == dict[k]);
            CHECK(d.tryGet(k)->asStringRef() == dict[k] && d.get(k, Value(vm, "zz")).asStringRef() == dict[k]);
        } else {
            CHECK(!d.tryGet(k) && d.get(k, Value(vm, "zz")).asStringRef() == "zz");
            CHECK_THROWS_MSG(d[k], "Dict has no key");
        }
        if (step % 50 == 0) {
            std::size_t i = 0;
            for (Value e : xs) CHECK(e.asStringRef() == list[i++]);
            CHECK(i == list.size());
            i = 0;
            for (auto [key, val] : d) { CHECK(key.asStringRef() == keys[i] && val.asStringRef() == dict[keys[i]]); ++i; }
            CHECK(i == keys.size());
            const std::vector<Value> items = st.items();
            CHECK(items.size() == set.size());
            for (std::size_t j = 0; j < items.size() && j < set.size(); ++j) CHECK(items[j].asStringRef() == set[j]);
            const std::vector<Value> ks = d.keys(), vs = d.values();
            for (std::size_t j = 0; j < ks.size() && j < keys.size(); ++j)
                CHECK(ks[j].asStringRef() == keys[j] && vs[j].asStringRef() == dict[keys[j]]);
            for (std::size_t j = 0; j < list.size(); ++j)
                CHECK(xs[static_cast<std::ptrdiff_t>(j)].asStringRef() == list[j] && Value(xs).at(static_cast<std::ptrdiff_t>(j)).asStringRef() == list[j]);
        }
    }
    vm.setGcThreshold(100000);
}

// Every wrapper store of a Handle the embedder hands in checks that it names a live object, and throws
// `<op>: the Handle is empty or stale` before changing anything: an empty Handle{}, and a handle whose object the
// collector freed (every allocation collecting). A live handle, also a fresh one, is still stored.
void storesRefuseAnEmptyOrStaleHandle() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    Handle stale = vm.makeString("collected");
    vm.makeString("churn");                               // collects the unrooted String
    CHECK(!vm.arena().holds(stale) && !vm.arena().holds(Handle{}));
    const auto refused = [](const char* op) { return std::string(op) + ": the Handle is empty or stale"; };
    List xs(vm, {1});
    Dict d(vm, {{"k", 1}});
    Set st(vm, {1});
    Value obj = Value::adopting(vm, vm.runSource("class P:\n    var f = 0\nP()\n"));
    Value fn = Value::adopting(vm, vm.runSource("Function(v): return v\n"));
    for (Handle bad : {Handle{}, stale}) {
        const Value view(vm, bad);
        CHECK_THROWS_MSG(xs.push(bad), refused("List::push").c_str());
        CHECK_THROWS_MSG(xs.push(view), refused("List::push").c_str());
        CHECK_THROWS_MSG(xs.set(0, view), refused("List::set").c_str());
        CHECK_THROWS_MSG(d.set("k", bad), refused("Dict::set").c_str());
        CHECK_THROWS_MSG(d.set(Value(vm, "k"), view), refused("Dict::set").c_str());
        CHECK_THROWS_MSG(d.set(bad, Value(vm, 2)), refused("Dict::set").c_str());
        CHECK_THROWS_MSG(st.add(bad), refused("Set::add").c_str());
        CHECK_THROWS_MSG(st.add(view), refused("Set::add").c_str());
        CHECK_THROWS_MSG(obj.setAttr("f", view), refused("Value::setAttr").c_str());
        CHECK_THROWS_MSG(List(vm, {1, bad}), refused("List(vm, {...})").c_str());
        CHECK_THROWS_MSG(List(vm, std::vector<Handle>{vm.none(), bad}), refused("List(vm, handles)").c_str());
        CHECK_THROWS_MSG(Dict(vm, {{"k", bad}}), refused("Dict(vm, {...})").c_str());
        CHECK_THROWS_MSG(Dict(vm, {{bad, 1}}), refused("Dict(vm, {...})").c_str());
        CHECK_THROWS_MSG(Set(vm, {bad}), refused("Set(vm, {...})").c_str());
        CHECK_THROWS_MSG(fn.call({bad}), refused("Value::call").c_str());
    }
    // Nothing was changed by a refused store.
    CHECK(xs.str() == "[1]" && d.str() == "{'k': 1}" && st.str() == "{1}" && obj.getAttr("f").asInt() == 0);
    // Live handles, fresh ones included (one per call), are stored as before.
    xs.push(vm.makeString("a"));
    xs.set(0, Value::adopting(vm, vm.makeString("b")));
    d.set("k", vm.makeString("c"));
    st.add(vm.makeString("d"));
    obj.setAttr("f", Value::adopting(vm, vm.makeString("e")));
    CHECK(xs.str() == "['b', 'a']" && d.str() == "{'k': 'c'}" && st.str() == "{1, 'd'}" && obj.getAttr("f").str() == "e");
    CHECK(List(vm, {1, vm.makeString("f")}).str() == "[1, 'f']" && fn.call({vm.makeString("g")}).str() == "g");
    vm.setGcThreshold(100000);
}

void rangeForOverASnapshot() {
    KiritoVM vm;
    Dict d(vm);
    Set s(vm);
    for (int i = 0; i < 40; ++i) {
        d.set("key" + std::to_string(i), Value(vm, "value" + std::to_string(i)));
        s.add(Value(vm, "elem" + std::to_string(i)));
    }
    std::string seen;
    for (auto [k, v] : d) {
        d.clear();
        vm.collectGarbage();
        vm.runSource("var churn = List(range(2000))\n");
        seen += k.asStringRef() + "=" + v.asStringRef() + ";";
    }
    CHECK(d.empty() && seen.find("key0=value0;") == 0 && seen.find("key39=value39;") != std::string::npos);
    CHECK(std::count(seen.begin(), seen.end(), ';') == 40);
    int n = 0;
    for (Value e : s) {
        s.discard(e);
        vm.collectGarbage();
        n += e.asStringRef().rfind("elem", 0) == 0;
    }
    CHECK(n == 40 && s.empty());
    // Empty containers, and the iterator protocol itself.
    CHECK(!(Dict(vm).begin() != Dict(vm).end()) && !(Set(vm).begin() != Set(vm).end()));
    Set three(vm, {1, 2, 3});
    auto it = three.begin();
    auto copy = it;
    CHECK(it != three.end() && !(it != copy));
    ++copy;
    CHECK(it != copy && (*it).asInt() == 1 && (*copy).asInt() == 2);
    ++copy;
    ++copy;
    CHECK(!(copy != three.end()));
}

}  // namespace

int main() {
    primitiveConstructors();
    emptyValue();
    aValueOfAnotherVmIsRejected();
    kindTestsAndReads();
    universalReads();
    operatorsAtTheLimits();
    operatorsMatchTheirKiritoSpelling();
    callAndAttributes();
    scalarWrappers();
    stringAndBytes();
    listWrapper();
    dictWrapper();
    setWrapper();
    containerOverloadsAndCycles();
    argsView();
    stringsMustBeUtf8();
    wrappersUnderGcPressure();
    wrappersKeepTheValueSurface();
    containerSnapshotsOutliveAClear();
    initializerListsRootTheFreshHandlesPassedIn();
    atRootsTheKeyItMakes();
    rangeForOverASnapshot();
    listRangeForStopsWhenTheListShrinks();
    wrappersAgainstAModelUnderGc();
    storesRefuseAnEmptyOrStaleHandle();
    return RUN_TESTS();
}
