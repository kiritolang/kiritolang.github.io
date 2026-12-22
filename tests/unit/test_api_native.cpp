// Extending Kirito from C++ (docs/pages/11-cpp-api.md, sections 6-8, 10, 14 and 18): the three NativeFunction
// shapes and their binding of arguments, NativeParam, makeMethod with Arity and minArgs, ModuleBuilder and
// NativeModule, the NativeClass defaults and every default protocol slot's error, lazy iteration
// (LazyIterator, nextUnpacked, roots, drainLazy, streamIterate, rootedIterate), serialization of a native type,
// the runtime helpers (applyCall, applyBinaryOp, applyUnaryOp, kiEquals, kiLessThan, isInstanceOf,
// typeMatches, inspectValue) and the argument helpers of native.hpp and bytes.hpp.
// Why C++ and not a .ki golden: every subject here is a C++ class, function or callback signature an embedder
// writes against; a Kirito program can only call what these produce, not construct or inspect them.

#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

std::string show(KiritoVM& vm, Handle h) { return vm.stringify(h); }

std::string joinHandles(KiritoVM& vm, std::span<const Handle> a) {
    std::string out;
    for (Handle h : a) out += (out.empty() ? "" : ",") + vm.stringify(h);
    return "[" + out + "]";
}

// Echo the received positional span, so a test sees exactly what the impl got.
Handle echo(KiritoVM& vm, std::span<const Handle> a) { return vm.makeString(joinHandles(vm, a)); }

void nativeFunctionShapes() {
    KiritoVM vm;
    RootScope rs(vm);
    // Shape 1: positional only, gets the span as written.
    Handle p = rs.add(vm.alloc(std::make_unique<NativeFunction>("pos", echo)));
    auto& pf = static_cast<NativeFunction&>(vm.arena().deref(p));
    CHECK(pf.name() == "pos" && !pf.hasSignature() && !pf.acceptsKwargs() && pf.params().empty() && pf.returnType().empty());
    CHECK(pf.kind() == ValueKind::NativeFunction && pf.typeName() == "Function" && show(vm, p) == "<function pos>");
    CHECK(show(vm, Value(vm, p).call({1, 2, 3})) == "[1,2,3]");
    CHECK(show(vm, Value(vm, p).call({})) == "[]");
    CHECK_THROWS_MSG(applyCall(vm, p, {}, std::vector<NamedArg>{{"x", vm.makeInt(1)}}),
                     "pos() got an unexpected keyword argument 'x'");
    CHECK(inspectValue(vm, p) == "pos(...)  [native]");
    // Shape 2: signatured; defaults fill in, keywords bind, the impl always gets one slot per parameter.
    Handle sep = rs.add(vm.makeString(", "));
    Handle s = rs.add(vm.alloc(std::make_unique<NativeFunction>(
        "sig", std::vector<NativeParam>{{"a", "Integer"}, {"b"}, {"sep", "String", sep}}, "String", echo)));
    auto& sf = static_cast<NativeFunction&>(vm.arena().deref(s));
    CHECK(sf.hasSignature() && !sf.acceptsKwargs() && sf.returnType() == "String" && sf.params().size() == 3);
    CHECK(sf.params()[0].name == "a" && sf.params()[0].annotation == "Integer" && !sf.params()[0].hasDefault);
    CHECK(sf.params()[1].annotation.empty() && sf.params()[2].hasDefault && sf.params()[2].defaultValue == sep);
    CHECK(inspectValue(vm, s) == "sig(a: Integer, b, sep: String = \", \") -> String");
    CHECK(show(vm, Value(vm, s).call({1, 2})) == "[1,2,, ]");                       // Value::call binds defaults
    CHECK(show(vm, Value(vm, s).call({1, 2, "-"})) == "[1,2,-]");
    std::vector<Handle> one{vm.makeInt(7)};
    CHECK(show(vm, applyCall(vm, s, one, std::vector<NamedArg>{{"b", vm.makeInt(8)}})) == "[7,8,, ]");
    CHECK(show(vm, applyCall(vm, s, {}, std::vector<NamedArg>{{"sep", sep}, {"b", vm.none()}, {"a", vm.makeInt(0)}}))
          == "[0,None,, ]");
    CHECK_THROWS_MSG(Value(vm, s).call({1}), "sig() missing required argument 'b'");
    CHECK_THROWS_MSG(Value(vm, s).call({1, 2, 3, 4}), "sig() takes at most 3 positional argument(s) but 4 given");
    CHECK_THROWS_MSG(applyCall(vm, s, one, std::vector<NamedArg>{{"z", vm.makeInt(1)}}),
                     "sig() got an unexpected keyword argument 'z'");
    CHECK_THROWS_MSG(applyCall(vm, s, one, std::vector<NamedArg>{{"a", vm.makeInt(1)}}),
                     "sig() got multiple values for argument 'a'");
    CHECK_THROWS_MSG(applyCall(vm, s, {}, std::vector<NamedArg>{{"b", vm.makeInt(1)}, {"b", vm.makeInt(2)}}),
                     "sig() got multiple values for argument 'b'");
    // bindArgs directly: the flat positional vector, with the same errors.
    std::vector<Handle> bound = sf.bindArgs(one, std::vector<NamedArg>{{"b", vm.none()}});
    CHECK(bound.size() == 3 && bound[0] == one[0] && bound[1] == vm.none() && bound[2] == sep);
    CHECK_THROWS_MSG(sf.bindArgs({}, {}), "sig() missing required argument 'a'");
    // The same calls from Kirito code, keywords included.
    vm.registerGlobal("sig", s);
    CHECK(show(vm, vm.runSource("sig(1, sep = \"|\", b = 2)\n")) == "[1,2,|]");
    CHECK_THROWS_MSG(vm.runSource("sig(1)\n"), "sig() missing required argument 'b'");
    // A zero-parameter signature rejects any argument.
    Handle z = rs.add(vm.alloc(std::make_unique<NativeFunction>("zero", std::vector<NativeParam>{}, "", echo)));
    CHECK(show(vm, Value(vm, z).call({})) == "[]");
    CHECK_THROWS_MSG(Value(vm, z).call({1}), "zero() takes at most 0 positional argument(s) but 1 given");
    CHECK(inspectValue(vm, z) == "zero()");
    // Shape 3: variadic and keyword-aware; positional and named arrive as written.
    Handle k = rs.add(vm.alloc(std::make_unique<NativeFunction>(
        "kw", [](KiritoVM& v, std::span<const Handle> pos, std::span<const NamedArg> named) -> Handle {
            std::string out = joinHandles(v, pos);
            for (const auto& na : named) out += ";" + na.name + "=" + v.stringify(na.value);
            return v.makeString(out);
        })));
    auto& kf = static_cast<NativeFunction&>(vm.arena().deref(k));
    CHECK(kf.acceptsKwargs() && !kf.hasSignature());
    CHECK(show(vm, kf.callKw(vm, one, std::vector<NamedArg>{{"z", vm.makeInt(1)}, {"a", vm.makeInt(2)}})) == "[7];z=1;a=2");
    CHECK(show(vm, Value(vm, k).call({1, 2})) == "[1,2]");
    vm.registerGlobal("kw", k);
    CHECK(show(vm, vm.runSource("kw(1, x = 2)\n")) == "[1];x=2");
    // captures are roots of the function (the mechanism makeMethod uses for self).
    Handle cap = vm.makeString("captured value");
    Handle withCap = rs.add(vm.alloc(std::make_unique<NativeFunction>(
        "cap", [cap](KiritoVM&, std::span<const Handle>) -> Handle { return cap; }, std::vector<Handle>{cap})));
    vm.collectGarbage();
    CHECK(show(vm, Value(vm, withCap).call({})) == "captured value");
}

// What used to surface as std::bad_function_call at the first call, or as a confusing bind error, is rejected
// where the NativeFunction is made; callKw follows the rule of a Kirito call for every shape.
void nativeFunctionMisuse() {
    KiritoVM vm;
    RootScope rs(vm);
    // An empty callable, in each of the three shapes.
    CHECK_THROWS_MSG(NativeFunction("e1", NativeFn{}), "NativeFunction 'e1': the C++ callable is empty");
    CHECK_THROWS_MSG(NativeFunction("e2", std::vector<NativeParam>{{"a"}}, "", NativeFn{}),
                     "NativeFunction 'e2': the C++ callable is empty");
    CHECK_THROWS_MSG(NativeFunction("e3", NativeFnKw{}), "NativeFunction 'e3': the C++ callable is empty");
    NativeFn moved = echo;
    const NativeFn taken = std::move(moved);
    CHECK(static_cast<bool>(taken));
    CHECK_THROWS_MSG(NativeFunction("e4", moved), "NativeFunction 'e4': the C++ callable is empty");   // NOLINT(bugprone-use-after-move)
    // A parameter declared twice, wherever the repeat is and whatever its annotation or default.
    using Sig = std::vector<NativeParam>;
    CHECK_THROWS_MSG(NativeFunction("d1", Sig{{"a"}, {"a"}}, "", echo), "NativeFunction 'd1': parameter 'a' is declared twice");
    CHECK_THROWS_MSG(NativeFunction("d2", Sig{{"a"}, {"b"}, {"c"}, {"b", "Integer", vm.none()}}, "", echo),
                     "NativeFunction 'd2': parameter 'b' is declared twice");
    CHECK_THROWS_MSG(NativeFunction("d3", Sig{{"x"}, {"y"}, {"x"}, {"y"}}, "", echo), "parameter 'x' is declared twice");
    CHECK_THROWS_MSG(NativeFunction("d4", Sig{{""}, {""}}, "", echo), "parameter '' is declared twice");
    // Names that differ only in case are distinct; so is every name of a long signature.
    Sig many;
    for (int i = 0; i < 64; ++i) many.emplace_back("p" + std::to_string(i));
    NativeFunction longSig("long", many, "", echo);
    CHECK(longSig.params().size() == 64);
    NativeFunction cased("cased", Sig{{"a"}, {"A"}}, "", echo);
    CHECK(cased.params().size() == 2);
    // callKw on a positional native: without keywords it is call(); with one it names the function and keyword.
    Handle p = rs.add(vm.alloc(std::make_unique<NativeFunction>("pos", echo)));
    auto& pf = static_cast<NativeFunction&>(vm.arena().deref(p));
    std::vector<Handle> two{vm.makeInt(1), vm.makeInt(2)};
    CHECK(show(vm, pf.callKw(vm, two, {})) == "[1,2]");
    CHECK_THROWS_MSG(pf.callKw(vm, two, std::vector<NamedArg>{{"x", vm.makeInt(3)}, {"y", vm.none()}}),
                     "pos() got an unexpected keyword argument 'x'");
    // callKw on a signatured native binds keywords exactly as a Kirito call does.
    Handle dash = rs.add(vm.makeString("-"));
    Handle s = rs.add(vm.alloc(std::make_unique<NativeFunction>("sig", Sig{{"a"}, {"b"}, {"sep", "String", dash}}, "", echo)));
    auto& sf = static_cast<NativeFunction&>(vm.arena().deref(s));
    std::vector<Handle> one{vm.makeInt(7)};
    CHECK(show(vm, sf.callKw(vm, one, std::vector<NamedArg>{{"b", vm.makeInt(8)}})) == "[7,8,-]");
    CHECK(show(vm, sf.callKw(vm, {}, std::vector<NamedArg>{{"sep", dash}, {"b", vm.none()}, {"a", vm.makeInt(0)}})) == "[0,None,-]");
    CHECK_THROWS_MSG(sf.callKw(vm, one, std::vector<NamedArg>{}), "sig() missing required argument 'b'");
    CHECK_THROWS_MSG(sf.callKw(vm, one, std::vector<NamedArg>{{"z", vm.makeInt(1)}}), "sig() got an unexpected keyword argument 'z'");
    CHECK_THROWS_MSG(sf.callKw(vm, one, std::vector<NamedArg>{{"a", vm.makeInt(1)}}), "sig() got multiple values for argument 'a'");
    CHECK_THROWS_MSG(sf.callKw(vm, std::vector<Handle>{vm.makeInt(1), vm.makeInt(2), dash, dash}, std::vector<NamedArg>{{"b", dash}}),
                     "sig() takes at most 3 positional argument(s) but 4 given");
    // Every callKw result equals applyCall's, the path a Kirito call takes.
    const std::vector<NamedArg> named{{"b", vm.makeInt(9)}, {"sep", dash}};
    CHECK(show(vm, sf.callKw(vm, one, named)) == show(vm, applyCall(vm, s, one, named)));
}

void makeMethodBinding() {
    KiritoVM vm;
    RootScope rs(vm);
    // params {key, default, extra}; minArgs 1 (key may not be skipped).
    Handle m = rs.add(makeMethod(vm, "setdefault", {"key", "default", "extra"}, echo, {}, 1));
    auto call = [&vm, m](std::vector<Handle> pos, std::vector<NamedArg> named) {
        return show(vm, applyCall(vm, m, pos, named));
    };
    Handle one = vm.makeInt(1), two = vm.makeInt(2), three = vm.makeInt(3);
    CHECK(call({one}, {}) == "[1]");                                  // the positional fast path: no padding
    CHECK_THROWS_MSG(call({}, {}), "setdefault() missing required argument 'key'");   // positional calls are counted too
    CHECK(call({one}, {{"extra", three}}) == "[1,None,3]");           // a skipped middle slot is None
    CHECK(call({}, {{"key", one}, {"default", two}}) == "[1,2]");      // trailing unset slots are dropped
    CHECK(call({one, two}, {{"extra", three}}) == "[1,2,3]");
    CHECK_THROWS_MSG(call({}, {{"default", two}}), "setdefault() missing required argument 'key'");
    CHECK_THROWS_MSG(call({one}, {{"key", two}}), "setdefault() got multiple values for argument 'key'");
    CHECK_THROWS_MSG(call({one}, {{"nope", two}}), "setdefault() got an unexpected keyword argument 'nope'");
    CHECK_THROWS_MSG(call({one, two, three, one}, {}), "setdefault() takes at most 3 positional argument(s) but 4 given");
    // Arity::Variadic lets extra positionals through to the impl.
    Handle v = rs.add(makeMethod(vm, "fmt", {"spec"}, echo, {}, 0, Arity::Variadic));
    CHECK(show(vm, Value(vm, v).call({1, 2, 3})) == "[1,2,3]");
    CHECK(show(vm, applyCall(vm, v, {}, std::vector<NamedArg>{{"spec", one}})) == "[1]");
    // Two required: a call names the first one it lacks, also when its keywords fill only an optional slot.
    Handle two_req = rs.add(makeMethod(vm, "replace", {"old", "new", "count"}, echo, {}, 2));
    CHECK_THROWS_MSG(Value(vm, two_req).call({1}), "replace() missing required argument 'new'");
    CHECK_THROWS_MSG(applyCall(vm, two_req, {}, std::vector<NamedArg>{{"old", one}}), "replace() missing required argument 'new'");
    CHECK_THROWS_MSG(applyCall(vm, two_req, {}, std::vector<NamedArg>{{"count", one}}), "replace() missing required argument 'old'");
    CHECK(show(vm, applyCall(vm, two_req, {}, std::vector<NamedArg>{{"new", two}, {"old", one}})) == "[1,2]");
    // A variadic method may require more arguments than it names: past its names only the count is reported.
    Handle counted = rs.add(makeMethod(vm, "pair", {"first"}, echo, {}, 2, Arity::Variadic));
    CHECK_THROWS_MSG(Value(vm, counted).call({1}), "pair() takes at least 2 positional argument(s) but 1 given");
    CHECK_THROWS_MSG(Value(vm, counted).call({}), "pair() missing required argument 'first'");
    CHECK(show(vm, Value(vm, counted).call({1, 2})) == "[1,2]");
    // A method is a shape-3 NativeFunction named after the method.
    const auto& nf = static_cast<const NativeFunction&>(vm.arena().deref(m));
    CHECK(nf.acceptsKwargs() && nf.name() == "setdefault");
    // Captures keep self alive as long as the method object.
    Handle self = vm.makeString("self");
    Handle bound = rs.add(makeMethod(vm, "who", {}, [self](KiritoVM& vv, std::span<const Handle>) -> Handle {
        return vv.makeString("I am " + vv.stringify(self));
    }, {self}));
    vm.collectGarbage();
    CHECK(show(vm, Value(vm, bound).call({})) == "I am self");
}

// makeMethod roots its captures across the allocation of the method itself: a capture made just for the method,
// held by nothing else yet, used to be collected by that allocation and leave the method a dangling capture.
struct Labelled : NativeClass<Labelled> {
    static constexpr const char* kTypeName = "Labelled";
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name != "label") return Object::getAttr(vm, self, name);
        const Handle text = vm.makeString("label of " + std::to_string(self.slot));   // fresh, rooted by nothing
        return makeMethod(vm, "label", {}, [text](KiritoVM&, std::span<const Handle>) -> Handle { return text; },
                          {self, text});
    }
};

void makeMethodRootsItsFreshCaptures() {
    KiritoVM vm;
    vm.registerGlobal("obj", vm.alloc(std::make_unique<Labelled>()));
    vm.setGcThreshold(1);                                              // the method's own allocation collects
    for (int i = 0; i < 20; ++i) {
        Value method = Value::adopting(vm, vm.runSource("obj.label\n"));
        std::vector<Handle> captured;
        static_cast<const NativeFunction&>(vm.arena().deref(method)).children(captured);
        CHECK(captured.size() == 2);
        for (Handle h : captured) CHECK(vm.arena().holds(h));
        CHECK(method.call({}).str().rfind("label of ", 0) == 0);
    }
    // From Kirito, with churn between taking the method and calling it.
    CHECK(vm.stringify(vm.runSource("var m = obj.label\nvar junk = []\nfor i in range(200):\n    junk.append(String(i))\nm()\n"))
              .rfind("label of ", 0) == 0);
    // An empty capture list and a capture that is interned need nothing and change nothing.
    RootScope rs(vm);
    Handle plain = rs.add(makeMethod(vm, "plain", {}, echo));
    Handle withNone = rs.add(makeMethod(vm, "withNone", {}, echo, {vm.none()}));
    CHECK(show(vm, Value(vm, plain).call({})) == "[]" && show(vm, Value(vm, withNone).call({})) == "[]");
    vm.setGcThreshold(100000);
}

// applyCall's hiddenLeading: a Kirito function leaves that many leading arguments (a bound receiver) out of the
// counts its arity error reports; one with no parameter to hide them in says so; a native callee binds its own
// arguments and is unaffected.
void applyCallHidesLeadingArguments() {
    KiritoVM vm;
    RootScope rs(vm);
    const std::vector<Handle> three{vm.makeInt(1), vm.makeInt(2), vm.makeInt(3)};   // interned: need no root
    Handle method = rs.add(vm.runSource("var method = Function(self, x): return x\nmethod\n"));
    CHECK_THROWS_MSG(applyCall(vm, method, three, {}, 1), "method() takes at most 1 positional argument(s) but 2 given");
    CHECK_THROWS_MSG(applyCall(vm, method, three, {}), "method() takes at most 2 positional argument(s) but 3 given");
    CHECK(show(vm, applyCall(vm, method, std::vector<Handle>{three[0], three[1]}, {}, 1)) == "2");
    Handle bare = rs.add(vm.runSource("var bare = Function(): return 0\nbare\n"));
    CHECK_THROWS_MSG(applyCall(vm, bare, std::vector<Handle>{three[0]}, {}, 1),
                     "bare() takes at most 0 positional argument(s) but 1 given (counting the bound receiver)");
    Handle native = rs.add(vm.alloc(std::make_unique<NativeFunction>("native", std::vector<NativeParam>{{"a"}}, "", echo)));
    CHECK_THROWS_MSG(applyCall(vm, native, three, {}, 1), "native() takes at most 1 positional argument(s) but 3 given");
}

// A LazyIterator holding a large buffer overrides pushRoots to register the buffer vector itself: the collector reads
// the vector as it is at each collection, so elements added during a pull are already rooted (the default pushRoots
// copies what roots() reported when the pull began, which a buffer filled inside the pull would outgrow).
struct Buffered : NativeClass<Buffered> {
    static constexpr const char* kTypeName = "Buffered";
    int* pushes;
    explicit Buffered(int* p) : pushes(p) {}
    struct Cursor : LazyIterator {
        std::vector<Handle> buffer;
        std::size_t taken = 0;
        int* pushes;
        explicit Cursor(int* p) : pushes(p) {}
        void roots(std::vector<Handle>& out) override { out.insert(out.end(), buffer.begin() + static_cast<std::ptrdiff_t>(taken), buffer.end()); }
        void pushRoots(KiritoVM& vm) override { ++*pushes; vm.pushAuxRoots(&buffer); }
        std::optional<Handle> next(KiritoVM& vm) override {
            if (buffer.empty())
                for (int k = 0; k < 60; ++k) buffer.push_back(vm.makeString("item" + std::to_string(k)));
            if (taken == buffer.size()) return std::nullopt;
            return buffer[taken++];
        }
    };
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override { return std::make_unique<Cursor>(pushes); }
};

void lazyIteratorRegistersItsOwnBuffer() {
    KiritoVM vm;
    int pushes = 0;
    vm.registerGlobal("buffered", vm.alloc(std::make_unique<Buffered>(&pushes)));
    vm.setGcThreshold(1);
    std::string expected;
    for (int k = 0; k < 60; ++k) expected += (k ? ", '" : "['") + std::string("item") + std::to_string(k) + "'";
    expected += "]";
    CHECK(show(vm, vm.runSource("var out = []\nfor s in buffered:\n    out.append(s + \"\")\nout\n")) == expected);
    // C++ consumers pull inside a LazyRootScope, which calls pushRoots.
    std::vector<std::string> seen;
    streamIterate(vm, vm.runSource("buffered\n"), "not iterable", [&](Handle h) {
        seen.push_back(Value(vm, h).asStringRef());
        vm.makeString("churn");
        return true;
    });
    CHECK(seen.size() == 60 && seen.front() == "item0" && seen.back() == "item59" && pushes > 0);
    vm.setGcThreshold(100000);
}

// ModuleBuilder::value stores the embedder's Handle: an empty or a collected one is refused and nothing is added;
// a live one is stored.
void moduleValueRefusesAnEmptyOrStaleHandle() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle mh = rs.add(vm.alloc(std::make_unique<ModuleValue>("built")));
    auto& mod = static_cast<ModuleValue&>(vm.arena().deref(mh));
    ModuleBuilder m(vm, mh, mod);
    Handle stale = vm.makeString("collected");
    vm.collectGarbage();
    CHECK(!vm.arena().holds(stale));
    CHECK_THROWS_MSG(m.value("empty", Handle{}), "ModuleBuilder::value: the Handle is empty or stale");
    CHECK_THROWS_MSG(m.value("stale", stale), "ModuleBuilder::value: the Handle is empty or stale");
    CHECK(mod.members.empty());
    m.value("fine", vm.makeString("ok"));
    CHECK(mod.members.size() == 1 && show(vm, mod.members.at("fine")) == "ok");
}

// A module whose member reads a sibling through moduleHandle() at call time, so a rebinding is seen.
struct ToolsModule : NativeModule {
    std::string name() const override { return "tools"; }
    void setup(ModuleBuilder& m) override {
        Handle self = m.moduleHandle();
        m.fn("raw", echo);
        m.fn("scaled", {{"x", "Integer"}, {"by", "Integer", m.vm().makeInt(2)}}, "Integer",
             [](KiritoVM& v, std::span<const Handle> a) -> Handle {
                 Args args(v, a, "scaled");
                 return v.makeInt(args.at(0).asInt("x") * args.at(1).asInt("by"));
             });
        m.kwfn("opts", [](KiritoVM& v, std::span<const Handle> pos, std::span<const NamedArg> named) -> Handle {
            return v.makeInt(static_cast<int64_t>(pos.size() * 10 + named.size()));
        });
        m.value("unit", m.vm().makeString("cm"));
        m.fn("readUnit", [self](KiritoVM& v, std::span<const Handle>) -> Handle {
            return Value(v, self).getAttr("unit");
        }).alias("rawAlias", "raw");
        CHECK_THROWS_MSG(m.alias("broken", "missing"), "alias target 'missing' not registered");
    }
};

void modulesFromCpp() {
    KiritoVM vm;
    vm.install<ToolsModule>();
    CHECK(show(vm, vm.runSource("import(\"tools\").raw(1, \"a\")\n")) == "[1,a]");
    CHECK(show(vm, vm.runSource("import(\"tools\").rawAlias(2)\n")) == "[2]");
    CHECK(show(vm, vm.runSource("var t = import(\"tools\")\n[t.scaled(5), t.scaled(5, by = 3), t.scaled(by = 4, x = 1)]\n"))
          == "[10, 15, 4]");
    CHECK(show(vm, vm.runSource("import(\"tools\").opts(1, 2, a = 1)\n")) == "21");
    // Kirito code cannot assign a module's members (2.0.0); C++ can, through ModuleValue::setMember, and the module's
    // own functions see the change.
    CHECK_THROWS_MSG(vm.runSource("var t = import(\"tools\")\nt.unit = \"mm\"\n"),
                     "cannot assign to 'unit' of module 'tools' from outside it");
    CHECK(show(vm, vm.runSource("import(\"tools\").readUnit()\n")) == "cm");
    Handle mod = vm.importModule("tools");
    static_cast<ModuleValue&>(vm.arena().deref(mod)).setMember(vm.arena(), "unit", vm.makeString("mm"));
    CHECK(show(vm, vm.runSource("import(\"tools\").readUnit()\n")) == "mm");
    const auto& mv = static_cast<const ModuleValue&>(vm.arena().deref(mod));
    CHECK(mv.name() == "tools" && mv.members.count("broken") == 0);
    CHECK(mv.members.at("raw") == mv.members.at("rawAlias"));
    const std::string described = inspectValue(vm, mod);
    CHECK(described.find("scaled(x: Integer, by: Integer = 2) -> Integer  [native]") != std::string::npos);
    CHECK(described.find("raw(...)  [native]") != std::string::npos);
    CHECK(described.find("unit: String") != std::string::npos);
    // ModuleValue::setMember carries the barrier and replaces.
    RootScope rs(vm);
    Handle mh = rs.add(vm.alloc(std::make_unique<ModuleValue>("handmade")));
    vm.collectGarbage();
    static_cast<ModuleValue&>(vm.arena().deref(mh)).setMember(vm.arena(), "k", vm.makeString("young"));
    vm.minorCollect();
    CHECK(show(vm, Value(vm, mh).getAttr("k")) == "young" && show(vm, mh) == "<module handmade>");
}

// A NativeClass with no overrides: the CRTP defaults and every default protocol slot's error.
struct Plain : NativeClass<Plain> {
    static constexpr const char* kTypeName = "Plain";
};
struct WithMembers : NativeClass<WithMembers> {
    static constexpr const char* kTypeName = "WithMembers";
    std::vector<std::string> inspectMembers() const override { return {"size: Integer", "grow(n) -> None"}; }
};

void nativeClassDefaults() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle a = rs.add(vm.alloc(std::make_unique<Plain>()));
    Handle b = rs.add(vm.alloc(std::make_unique<Plain>()));
    Value va(vm, a);
    CHECK(va.kind() == ValueKind::Instance && va.typeName() == "Plain" && va.truthy() && va.str() == "<Plain>");
    CHECK(va == va && !(va == Value(vm, b)));                         // identity equality
    CHECK(vm.arena().deref(a).serialTypeName() == "Plain" && !vm.arena().deref(a).hashable());
    CHECK(!va.isBytes() && dynamic_cast<InstanceValue*>(&vm.arena().deref(a)) == nullptr);
    CHECK_THROWS_MSG(va + Value(vm, 1), "type 'Plain' does not support the binary operator '+' with 'Integer'");
    CHECK_THROWS_MSG(va < Value(vm, b), "type 'Plain' does not support the binary operator '<' with 'Plain'");
    CHECK_THROWS_MSG(-va, "type 'Plain' does not support the unary operator '-'");
    CHECK_THROWS_MSG(va.call({}), "type 'Plain' is not callable");
    CHECK_THROWS_MSG(va.getAttr("x"), "type 'Plain' has no attribute 'x'");
    CHECK_THROWS_MSG(va.setAttr("x", Value(vm, 1)), "type 'Plain' has no attribute 'x'");
    CHECK_THROWS_MSG(va.at(0), "type 'Plain' is not indexable");
    CHECK_THROWS_MSG(va.len(), "type 'Plain' has no length");
    CHECK_THROWS_MSG(va.items(), "type 'Plain' is not iterable");
    CHECK_THROWS_MSG(va.contains(Value(vm, 1)), "type 'Plain' does not support 'in'");
    CHECK_THROWS_MSG(va.hash(), "unhashable type 'Plain'");
    CHECK_THROWS_MSG(vm.arena().deref(a).hash(), "unhashable type 'Plain'");
    std::vector<Handle> key{vm.makeInt(0)};
    CHECK_THROWS_MSG(vm.arena().deref(a).setItem(vm, key, vm.none()), "type 'Plain' does not support item assignment");
    CHECK_THROWS_MSG(vm.arena().deref(a).slice(vm, vm.none(), vm.none(), vm.none()), "type 'Plain' does not support slicing");
    CHECK(vm.arena().deref(a).lazyIterate(vm, a) == nullptr);
    // The same errors from Kirito code, which catches them as Strings.
    vm.registerGlobal("p", a);
    CHECK(show(vm, vm.runSource("var r = \"\"\ntry:\n    p[0] = 1\ncatch String as e:\n    r = e\nr\n"))
          == "type 'Plain' does not support item assignment");
    CHECK_THROWS_MSG(vm.runSource("Set([p])\n"), "unhashable type 'Plain'");
    // A member listed by inspectMembers is reported read-only, not missing.
    Handle w = rs.add(vm.alloc(std::make_unique<WithMembers>()));
    CHECK_THROWS_MSG(Value(vm, w).setAttr("size", Value(vm, 1)), "cannot assign to 'size': it is read-only on type 'WithMembers'");
    CHECK_THROWS_MSG(Value(vm, w).setAttr("grow", Value(vm, 1)), "cannot assign to 'grow': it is read-only on type 'WithMembers'");
    CHECK_THROWS_MSG(Value(vm, w).setAttr("siz", Value(vm, 1)), "type 'WithMembers' has no attribute 'siz'");
    CHECK(inspectValue(vm, w).find("size: Integer") != std::string::npos);
    // singleKey: exactly one index.
    std::vector<Handle> two{vm.makeInt(0), vm.makeInt(1)};
    CHECK(singleKey(vm.arena().deref(a), key) == key[0]);
    CHECK_THROWS_MSG(singleKey(vm.arena().deref(a), two), "type 'Plain' takes exactly one index");
    CHECK_THROWS_MSG(singleKey(vm.arena().deref(a), {}), "type 'Plain' takes exactly one index");
}

// Lazy iteration: pairs [i, 10 * i]; supports nextUnpacked, and buffers its next element in a handle it must
// report through roots() (a fresh Float nobody else holds).
struct Pairs : NativeClass<Pairs> {
    static constexpr const char* kTypeName = "Pairs";
    int64_t n;
    int* unpacked;
    int* plain;
    Pairs(int64_t count, int* u, int* p) : n(count), unpacked(u), plain(p) {}
    struct Cursor : LazyIterator {
        int64_t i = 0, n;
        int* unpacked;
        int* plain;
        Handle buffered{};
        Cursor(int64_t count, int* u, int* p) : n(count), unpacked(u), plain(p) {}
        void roots(std::vector<Handle>& out) override { if (buffered.generation) out.push_back(buffered); }
        Handle element(KiritoVM& vm) {
            RootScope rs(vm);
            Handle second = rs.add(buffered);
            List pair(vm, {Value(vm, i), Value(vm, second)});
            return pair;
        }
        void refill(KiritoVM& vm) { buffered = vm.makeFloat(static_cast<double>(10 * (i + 1)) + 0.5); }
        std::optional<Handle> next(KiritoVM& vm) override {
            if (i >= n) return std::nullopt;
            ++*plain;
            if (!buffered.generation) refill(vm);
            Handle out = element(vm);
            RootScope rs(vm);
            rs.add(out);
            ++i;
            refill(vm);
            return out;
        }
        PullResult nextUnpacked(KiritoVM& vm, std::span<Handle> out) override {
            if (out.size() != 2) return PullResult::Unsupported;
            if (i >= n) return PullResult::Exhausted;
            ++*unpacked;
            if (!buffered.generation) refill(vm);
            out[0] = vm.makeInt(i);
            out[1] = buffered;
            ++i;
            refill(vm);
            return PullResult::Filled;
        }
    };
    std::unique_ptr<LazyIterator> lazyIterate(KiritoVM&, Handle) override { return std::make_unique<Cursor>(n, unpacked, plain); }
    std::optional<std::vector<Handle>> iterate(KiritoVM& vm) override {
        RootScope rs(vm);
        Cursor all(n, unpacked, plain);
        return drainLazy(vm, all, rs);
    }
};

void lazyIteration() {
    KiritoVM vm;
    vm.setGcThreshold(1);                                              // every allocation collects
    int unpacked = 0, plain = 0;
    RootScope rs(vm);
    Handle p = rs.add(vm.alloc(std::make_unique<Pairs>(4, &unpacked, &plain)));
    vm.registerGlobal("pairs", p);
    // for a, b in ...: nextUnpacked, no List per element.
    CHECK(show(vm, vm.runSource("var s = 0.0\nfor a, b in pairs:\n    s = s + a + b\ns\n")) == "108.0");
    CHECK(unpacked == 4 && plain == 0);
    // A plain for, List(...), and the C++ consumers use next(); the buffered element survives every pull.
    CHECK(show(vm, vm.runSource("List(pairs)\n")) == "[[0, 10.5], [1, 20.5], [2, 30.5], [3, 40.5]]");
    CHECK(plain == 4);
    // A part count that does not match falls back to next(), which reports the mismatch.
    CHECK_THROWS_MSG(vm.runSource("for a, b, c in pairs:\n    pass\n"), "expected 3 values to unpack, got 2");
    // Value::items() uses iterate(), which drains a cursor with drainLazy.
    std::vector<Value> items = Value(vm, p).items();
    CHECK(items.size() == 4 && items[3].str() == "[3, 40.5]");
    // streamIterate: lazy, stops when fn returns false.
    int visited = 0;
    streamIterate(vm, p, "not iterable", [&visited](Handle) { return ++visited < 2; });
    CHECK(visited == 2);
    // ... and eager, over a List.
    Handle list = rs.add(vm.runSource("[1, 2, 3]\n"));
    int64_t sum = 0;
    streamIterate(vm, list, "not iterable", [&vm, &sum](Handle h) { sum += Value(vm, h).asInt(); return true; });
    CHECK(sum == 6);
    CHECK_THROWS_MSG(streamIterate(vm, vm.makeInt(5), "custom: 5 is not iterable", [](Handle) { return true; }),
                     "custom: 5 is not iterable, got 'Integer'");
    // rootedIterate: every element rooted in the given scope.
    {
        RootScope elems(vm);
        std::vector<Handle> all = rootedIterate(vm, p, elems, "not iterable");
        for (int k = 0; k < 10; ++k) vm.makeFloat(k);
        CHECK(all.size() == 4 && show(vm, all[0]) == "[0, 10.5]");
    }
    // LazyRootScope: what a lazy source reports through roots() is rooted while the scope lives, and only then.
    {
        Pairs::Cursor cursor(2, &unpacked, &plain);
        cursor.refill(vm);
        const Handle buffered = cursor.buffered;
        {
            LazyRootScope held(vm, cursor);
            vm.collectGarbage();
            CHECK(Value(vm, buffered).asFloat() == 10.5);
        }
        vm.collectGarbage();
        CHECK_THROWS_MSG(vm.arena().deref(buffered), "dangling handle (stale generation)");
    }
    // drainLazy over an infinite cursor with a limit stops at the limit.
    struct Forever : LazyIterator {
        int64_t i = 0;
        std::optional<Handle> next(KiritoVM& v) override { return v.makeInt(i++); }
    } forever;
    {
        RootScope elems(vm);
        std::vector<Handle> first = drainLazy(vm, forever, elems, 5);
        CHECK(first.size() == 5 && Value(vm, first[4]).asInt() == 4);
    }
    vm.setGcThreshold(100000);
}

// A native type serialized through _getstate_/_setstate_ and a deserializer registered under serialTypeName().
struct Tally : NativeClass<Tally> {
    static constexpr const char* kTypeName = "Tally";
    int64_t total = 0;
    std::string serialTypeName() const override { return "app.Tally"; }
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "total") return vm.makeInt(total);
        if (name == "_getstate_")
            return makeMethod(vm, "_getstate_", {}, [self](KiritoVM& v, std::span<const Handle>) -> Handle {
                return v.makeInt(static_cast<Tally&>(v.arena().deref(self)).total);
            }, {self});
        if (name == "_setstate_")
            return makeMethod(vm, "_setstate_", {"state"}, [self](KiritoVM& v, std::span<const Handle> a) -> Handle {
                static_cast<Tally&>(v.arena().deref(self)).total = Args(v, a, "_setstate_").at(0).asInt("state");
                return v.none();
            }, {self}, 1);
        return Object::getAttr(vm, self, name);
    }
};
struct Opaque : NativeClass<Opaque> {
    static constexpr const char* kTypeName = "Opaque";
};

// A native type with _getstate_ but no _setstate_: its value could be written but never read back.
struct StateOnly : NativeClass<StateOnly> {
    static constexpr const char* kTypeName = "StateOnly";
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "_getstate_")
            return makeMethod(vm, "_getstate_", {}, [](KiritoVM& v, std::span<const Handle>) -> Handle { return v.makeInt(5); },
                              {self});
        return Object::getAttr(vm, self, name);
    }
};

// A native type whose length() is whatever it was built with; nullopt stands for "no length".
struct Sized : NativeClass<Sized> {
    static constexpr const char* kTypeName = "Sized";
    std::optional<int64_t> n;
    explicit Sized(std::optional<int64_t> x) : n(x) {}
    std::optional<int64_t> length(KiritoVM&) override { return n; }
};

void registerTally(KiritoVM& vm) {
    vm.registerDeserializer("app.Tally", [](KiritoVM& v, Handle) -> Handle { return v.alloc(std::make_unique<Tally>()); });
    vm.registerGlobal("Tally", vm.alloc(std::make_unique<NativeFunction>(
        "Tally", std::vector<NativeParam>{{"total", "Integer"}}, "Tally",
        [](KiritoVM& v, std::span<const Handle> a) -> Handle {
            auto t = std::make_unique<Tally>();
            t->total = Args(v, a, "Tally").at(0).asInt("total");
            return v.alloc(std::move(t));
        })));
}

void nativeSerialization() {
    KiritoVM vm;
    registerTally(vm);
    // serialize, dump and copy all rebuild the native type through the deserializer.
    CHECK(show(vm, vm.runSource("var s = import(\"serialize\")\ns.loads(s.dumps([Tally(41), Tally(1)]))[0].total\n")) == "41");
    CHECK(show(vm, vm.runSource("var d = import(\"dump\")\nd.loads(d.dumps({\"t\": Tally(7)}))[\"t\"].total\n")) == "7");
    // A shared value stays shared.
    CHECK(show(vm, vm.runSource("var s = import(\"serialize\")\nvar t = Tally(3)\nvar back = s.loads(s.dumps([t, t]))\n"
                                "back[0] == back[1]\n")) == "True");
    // A VM without the registration refuses, naming the stored type name.
    std::string text = Value(vm, vm.runSource("import(\"serialize\").dumps(Tally(5))\n")).asStringRef();
    KiritoVM other;
    other.registerGlobal("blob", Value(other, text));
    CHECK_THROWS_MSG(other.runSource("import(\"serialize\").loads(blob)\n"),
                     "cannot deserialize 'app.Tally': no class or registered deserializer in this VM");
    // A Kirito class named like the type cannot stand in for it.
    other.runSource("class Tally:\n    var total = 0\n");
    CHECK_THROWS_MSG(other.runSource("import(\"serialize\").loads(blob)\n"), "no class or registered deserializer");
    // A native type without _getstate_ is rejected when saved.
    vm.registerGlobal("opaque", vm.alloc(std::make_unique<Opaque>()));
    CHECK_THROWS_MSG(vm.runSource("import(\"serialize\").dumps(opaque)\n"),
                     "type 'Opaque' (define _getstate_/_setstate_ to make it serializable)");
    CHECK_THROWS_MSG(vm.runSource("import(\"dump\").dumps([opaque])\n"),
                     "type 'Opaque' (define _getstate_/_setstate_ to make it serializable)");
    // One with _getstate_ but no _setstate_ is refused when saved, as such a class is: the save used to succeed and
    // write a blob no VM could load.
    vm.registerDeserializer("StateOnly", [](KiritoVM& v, Handle) -> Handle { return v.alloc(std::make_unique<StateOnly>()); });
    vm.registerGlobal("stateonly", vm.alloc(std::make_unique<StateOnly>()));
    CHECK_THROWS_MSG(vm.runSource("import(\"serialize\").dumps([1, stateonly])\n"),
                     "cannot serialize 'StateOnly': it defines _getstate_ but no _setstate_");
    CHECK_THROWS_MSG(vm.runSource("import(\"dump\").dumps({\"s\": stateonly})\n"),
                     "cannot serialize 'StateOnly': it defines _getstate_ but no _setstate_");
    CHECK_THROWS_MSG(vm.runSource("import(\"copy\").deepcopy(stateonly)\n"), "it defines _getstate_ but no _setstate_");
    // dumpfmt::write / read: the C++ form of the dump format, across two VMs.
    RootScope rs(vm);
    Handle t = rs.add(vm.runSource("{\"n\": [1, 2.5, \"x\"], \"t\": Tally(9)}\n"));
    std::string blob = dumpfmt::write(vm, t);
    KiritoVM reader;
    registerTally(reader);
    RootScope rr(reader);
    Handle back = rr.add(dumpfmt::read(reader, blob));
    CHECK(reader.stringify(Value(reader, back).get("n")) == "[1, 2.5, 'x']");
    CHECK(Value(reader, back).get("t").getAttr("total").asInt() == 9);
    CHECK_THROWS_MSG(dumpfmt::read(reader, std::string("not a dump blob")), "bad dump header");
    CHECK_THROWS_MSG(dumpfmt::read(reader, std::string()), "truncated dump data");
    CHECK_THROWS_MSG(dumpfmt::read(reader, blob.substr(0, blob.size() / 2)), "truncated dump data");
    CHECK_THROWS_MSG(dumpfmt::read(reader, blob + "x"), "trailing data after dump root");
    // The reader is usable after every refusal.
    CHECK(Value(reader, dumpfmt::read(reader, blob)).get("t").getAttr("total").asInt() == 9);
}

// len() and Value::len() read a native type's length(): nullopt is "no length" (len() used to throw the C++ text
// "bad optional access"), and a negative length, a bug of the type, is refused (len() returned it, Value::len() turned
// it into a huge size_t).
void nativeLength() {
    KiritoVM vm;
    vm.registerGlobal("sized", vm.alloc(std::make_unique<NativeFunction>(
        "sized", [](KiritoVM& v, std::span<const Handle> a) -> Handle {
            Value x(v, a[0]);
            return v.alloc(std::make_unique<Sized>(x.isNone() ? std::nullopt : std::optional<int64_t>(x.asInt())));
        })));
    CHECK(show(vm, vm.runSource("[len(sized(0)), len(sized(7)), len(sized(9223372036854775807))]\n")) ==
          "[0, 7, 9223372036854775807]");
    CHECK_THROWS_MSG(vm.runSource("len(sized(None))\n"), "type 'Sized' has no length");
    CHECK(show(vm, vm.runSource("var r = \"\"\ntry:\n    len(sized(None))\ncatch as e:\n    r = e\nr\n")) ==
          "type 'Sized' has no length");
    CHECK_THROWS_MSG(vm.runSource("len(sized(-1))\n"), "type 'Sized' reported a negative length -1");
    CHECK_THROWS_MSG(vm.runSource("len(sized(-9223372036854775807 - 1))\n"),
                     "type 'Sized' reported a negative length -9223372036854775808");
    RootScope rs(vm);
    Value none = Value::adopting(vm, vm.runSource("sized(None)\n"));
    Value neg = Value::adopting(vm, vm.runSource("sized(-5)\n"));
    Value three = Value::adopting(vm, vm.runSource("sized(3)\n"));
    CHECK_THROWS_MSG(none.len(), "type 'Sized' has no length");
    CHECK_THROWS_MSG(neg.len(), "type 'Sized' reported a negative length -5");
    CHECK(three.len() == 3);
    CHECK_THROWS_MSG(lengthOf(vm, vm.arena().deref(vm.makeInt(4))), "type 'Integer' has no length");
    CHECK(lengthOf(vm, vm.arena().deref(three)) == 3);
}


// NativeModuleState (section 7): the C++-only state a module sets with ModuleBuilder::state. nativeModuleState imports
// the module on first use, Kirito code can neither see nor replace it, and a module without that state (or with
// another type of state) is refused.
struct CounterState : NativeModuleState {
    int64_t calls = 0;
};
struct OtherState : NativeModuleState {};
struct CountingModule : NativeModule {
    std::string name() const override { return "counting"; }
    void setup(ModuleBuilder& m) override {
        m.state(std::make_unique<CounterState>());
        m.fn("tick", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return vm.makeInt(++nativeModuleState<CounterState>(vm, "counting").calls);
        });
    }
};
void moduleState() {
    KiritoVM vm;
    vm.install<CountingModule>();
    CHECK(nativeModuleState<CounterState>(vm, "counting").calls == 0);              // imports it
    CHECK(show(vm, vm.runSource("var c = import(\"counting\")\n[c.tick(), c.tick()]\n")) == "[1, 2]");
    CHECK(nativeModuleState<CounterState>(vm, "counting").calls == 2);
    // Kirito code cannot rebind a module's members (2.0.0), and the state is out of its reach either way.
    CHECK_THROWS_MSG(vm.runSource("var c = import(\"counting\")\nc.state = 5\n"),
                     "cannot assign to 'state' of module 'counting' from outside it");
    CHECK_THROWS_MSG(vm.runSource("var c = import(\"counting\")\nc.nativeState = 6\n"),
                     "cannot assign to 'nativeState' of module 'counting' from outside it");
    CHECK(show(vm, vm.runSource("import(\"counting\").tick()\n")) == "3");
    CHECK(show(vm, vm.runSource("inspect(import(\"counting\"))\n")).find("calls") == std::string::npos);
    CHECK_THROWS_MSG(nativeModuleState<OtherState>(vm, "counting"), "internal error: module 'counting' has no native state");
    CHECK_THROWS_MSG(nativeModuleState<CounterState>(vm, "math"), "internal error: module 'math' has no native state");
    CHECK_THROWS_MSG(nativeModuleState<CounterState>(vm, "no_such_module_here"), "no module named 'no_such_module_here'");
    // Each VM has its own.
    KiritoVM other;
    other.install<CountingModule>();
    CHECK(nativeModuleState<CounterState>(other, "counting").calls == 0);
}

// Classes, instances and the _super_ proxy from C++ (section 12): ClassValue::callFull binds keywords like a Kirito
// call, InstanceValue::callKw forwards to _call_, and SuperValue is what self._super_() returns.
void classesFromCpp() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    RootScope rs(vm);
    Handle classes = rs.add(vm.runSource(
        "class Base:\n    var _init_ = Function(self, x, y = 2):\n        self.x = x\n        self.y = y\n"
        "    var who = Function(self): return \"base\"\n"
        "class Kid(Base):\n    var who = Function(self): return \"kid\"\n"
        "    var up = Function(self): return self._super_()\n"
        "    var _call_ = Function(self, a, b = 10): return a * b\n"
        "[Base, Kid]\n"));
    Handle base = List(vm, classes)[0], kid = List(vm, classes)[1];
    auto& kidClass = static_cast<ClassValue&>(vm.arena().deref(kid));
    std::vector<Handle> pos{vm.makeInt(1)};
    std::vector<NamedArg> named{{"y", vm.makeInt(7)}};
    Value inst = Value::adopting(vm, kidClass.callFull(vm, pos, named));
    CHECK(inst.getAttr("x").asInt() == 1 && inst.getAttr("y").asInt() == 7);
    Value dflt = Value::adopting(vm, kidClass.callFull(vm, pos, {}));
    CHECK(dflt.getAttr("y").asInt() == 2);
    std::vector<NamedArg> both{{"x", vm.makeInt(3)}};
    CHECK_THROWS_MSG(kidClass.callFull(vm, pos, both), "got multiple values for argument 'x'");
    std::vector<NamedArg> unknown{{"z", vm.makeInt(3)}};
    CHECK_THROWS_MSG(kidClass.callFull(vm, pos, unknown), "got an unexpected keyword argument 'z'");
    CHECK_THROWS_MSG(kidClass.callFull(vm, {}, {}), "missing required argument 'x'");
    CHECK(kidClass.hasBase && kidClass.base == base && kidClass.findMethod(vm.arena(), "_init_") != nullptr);
    CHECK(static_cast<ClassValue&>(vm.arena().deref(base)).base == Handle{});
    auto& instObj = static_cast<InstanceValue&>(vm.arena().deref(inst));
    CHECK(instObj.cls == kid && instObj.className == "Kid" && instObj.findMethod(vm.arena(), "who") != nullptr);
    std::vector<NamedArg> bkw{{"b", vm.makeInt(3)}};
    std::vector<Handle> a5{vm.makeInt(5)};
    CHECK(Value::adopting(vm, instObj.callKw(vm, a5, bkw)).asInt() == 15);
    // The _super_ proxy: an Instance-kind object named Super, equal only to itself, holding the receiver alive.
    Value sup = inst.getAttr("up").call({});
    auto* proxy = dynamic_cast<SuperValue*>(&vm.arena().deref(sup));
    CHECK(proxy != nullptr && proxy->instance == inst.handle() && proxy->startClass == base);
    CHECK(sup.kind() == ValueKind::Instance && sup.typeName() == "Super" && sup.str() == "<Super object>" && sup.truthy());
    CHECK(sup.getAttr("who").call({}).asStringRef() == "base");
    Value sup2 = inst.getAttr("up").call({});
    CHECK(sup == sup && !(sup == sup2));
    std::vector<Handle> kids;
    proxy->children(kids);
    CHECK(kids.size() == 2 && kids[0] == inst.handle() && kids[1] == base);
    PinnedHandle keep(sup);
    inst = Value();
    dflt = Value();
    vm.collectGarbage();
    CHECK(keep.value().getAttr("who").call({}).asStringRef() == "base");                 // the receiver survives
    CHECK(Value(vm, static_cast<SuperValue&>(vm.arena().deref(keep)).instance).getAttr("x").asInt() == 1);
}

// isStopIteration (section 18): the built-in StopIteration class, an instance of it or of a subclass, and nothing else
// (not Handle{}, not a same-named class of another module).
void stopIterationTest() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle vals = rs.add(vm.runSource(
        "class Done(StopIteration):\n    pass\nclass StopIterationLookalike:\n    pass\n"
        "[StopIteration, StopIteration(), Done(), Done, StopIterationLookalike(), 1, None]\n"));
    List l(vm, vals);
    CHECK(isStopIteration(vm, l[0]) && isStopIteration(vm, l[1]) && isStopIteration(vm, l[2]));
    CHECK(!isStopIteration(vm, l[4]) && !isStopIteration(vm, l[5]) && !isStopIteration(vm, l[6]));
    CHECK(!isStopIteration(vm, Handle{}));
    Handle stale = vm.makeString("collected");
    vm.collectGarbage();
    CHECK_THROWS_MSG(isStopIteration(vm, stale), "dangling handle (stale generation)");
    CHECK(vm.stopIterationClass() == l[0].handle());
    CHECK(!isStopIteration(vm, l[3]));                     // a subclass itself is not: only the class, by identity
}

// bindKeywordSlots (section 8): the binding makeMethod uses, for a type whose own callKw takes keywords.
void keywordSlotBinding() {
    KiritoVM vm;
    const std::vector<std::string> params{"a", "b", "c"};
    const Handle one = vm.makeInt(1), two = vm.makeInt(2), three = vm.makeInt(3);
    auto bind = [&](std::vector<Handle> pos, std::vector<NamedArg> named, std::size_t minArgs = 0) {
        return bindKeywordSlots(vm, "m", params, minArgs, pos, named);
    };
    CHECK((bind({one}, {{"c", three}}) == std::vector<Handle>{one, vm.none(), three}));   // a hole becomes None
    CHECK((bind({}, {{"b", two}}) == std::vector<Handle>{vm.none(), two}));              // trailing unset dropped
    CHECK((bind({one, two}, {}) == std::vector<Handle>{one, two}));
    CHECK((bind({one, two, three, one}, {}) == std::vector<Handle>{one, two, three, one}));   // the caller counts positionals
    CHECK(bind({}, {}).empty());
    CHECK_THROWS_MSG(bind({}, {{"d", one}}), "m() got an unexpected keyword argument 'd'");
    CHECK_THROWS_MSG(bind({one}, {{"a", two}}), "m() got multiple values for argument 'a'");
    CHECK_THROWS_MSG(bind({}, {{"b", two}, {"b", three}}), "m() got multiple values for argument 'b'");
    CHECK_THROWS_MSG(bind({}, {{"c", three}}, 2), "m() missing required argument 'a'");
    CHECK_THROWS_MSG(bind({one}, {}, 2), "m() missing required argument 'b'");
    CHECK_THROWS_MSG(bind({one, two, three}, {}, 5), "m() takes at least 5 positional argument(s) but 3 given");
    CHECK((bind({one, two}, {{"c", three}}, 2) == std::vector<Handle>{one, two, three}));
    CHECK_THROWS_MSG(bindKeywordSlots(vm, "", params, 0, {}, std::vector<NamedArg>{{"q", one}}),
                     "function got an unexpected keyword argument 'q'");
}

// A hashable native type keys a Dict and a Set through bucketHash (seeded), while hash.hash returns its stable hash().
// An override of bucketHash changes only where an entry sits, never what is found.
struct Key : NativeClass<Key> {
    static constexpr const char* kTypeName = "Key";
    int64_t id;
    bool clumped;
    Key(int64_t i, bool c) : id(i), clumped(c) {}
    bool equals(const ObjectArena&, const Object& other) const override {
        auto* o = dynamic_cast<const Key*>(&other);
        return o && o->id == id;
    }
    bool hashable() const override { return true; }
    HashValue hash() const override { return hashmix::hashInt(id); }
    std::size_t bucketHash(std::uint64_t seed) const override {
        return clumped ? static_cast<std::size_t>(seed & 3) : NativeClass<Key>::bucketHash(seed);   // all collide
    }
};
void hashableNativeKeys() {
    for (bool clumped : {false, true}) {
        KiritoVM vm(42);
        vm.registerGlobal("key", vm.alloc(std::make_unique<NativeFunction>(
            "key", [clumped](KiritoVM& v, std::span<const Handle> a) -> Handle {
                return v.alloc(std::make_unique<Key>(Value(v, a[0]).asInt(), clumped));
            })));
        CHECK(show(vm, vm.runSource(
                  "var d = {}\nfor i in range(300):\n    d[key(i % 100)] = i\n"
                  "var s = Set()\nfor i in range(250):\n    s.add(key(i % 50))\n"
                  "[len(d), d[key(7)], len(s), key(49) in s, key(50) in s, key(3) == key(3), key(3) == 3]\n")) ==
              "[100, 207, 50, True, False, True, False]");
        CHECK(show(vm, vm.runSource("import(\"hash\").hash(key(12345)) == import(\"hash\").hash(key(12345))\n")) == "True");
        RootScope rs(vm);
        Value k = Value::adopting(vm, vm.runSource("key(9)\n"));
        CHECK(k.hash() == hashmix::hashInt(9));
        CHECK(show(vm, vm.runSource("import(\"hash\").hash(key(9))\n")) ==
              std::to_string(static_cast<int64_t>(hashmix::hashInt(9))));
    }
}

// An embedder that moves a List's elements itself calls gcReorderShift, and one that grows a value in place reports
// it with notePayloadGrowth then offers a collection with collectIfDue (sections 10 and 11).
void manualListMutation() {
    KiritoVM vm;
    RootScope rs(vm);
    List l(vm);
    for (int i = 0; i < 64; ++i) l.push(Value(vm, "old" + std::to_string(i)));
    vm.collectGarbage();                                         // the list and its elements are old now
    auto& raw = static_cast<ListVal&>(vm.arena().deref(l));
    raw.setElem(vm.arena(), 0, vm.makeString("young"));          // a young child behind the barrier, on card 0
    std::reverse(raw.elems.begin(), raw.elems.end());            // moved to the last slot, off its card
    raw.gcReorderShift();
    vm.minorCollect();
    vm.minorCollect();
    CHECK(l[-1].asStringRef() == "young" && l[0].asStringRef() == "old63");
    raw.insertElem(vm.arena(), 1, vm.makeString("inserted"));
    vm.minorCollect();
    CHECK(l[1].asStringRef() == "inserted" && l.size() == 65);
    // Payload growth: a large in-place growth makes a collection due, and collectIfDue runs it.
    const std::size_t majors = vm.gcMajorCount(), minors = vm.gcMinorCount();
    const std::size_t before = raw.nativeBytes();
    raw.elems.reserve(raw.elems.size() + (std::size_t{80} << 20) / sizeof(Handle));   // ~80 MB of slots
    vm.arena().notePayloadGrowth(raw, before);
    vm.collectIfDue();
    CHECK(vm.gcMajorCount() + vm.gcMinorCount() > majors + minors);
    vm.arena().notePayloadGrowth(raw, raw.nativeBytes());       // no growth: nothing noted
    const std::size_t after = vm.gcMajorCount() + vm.gcMinorCount();
    vm.collectIfDue();
    CHECK(vm.gcMajorCount() + vm.gcMinorCount() == after);
    raw.elems.shrink_to_fit();
}

void runtimeHelpers() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle cls = rs.add(vm.runSource(
        "class Base:\n    var _init_ = Function(self, x, y = 2):\n        self.x = x\n        self.y = y\n"
        "    var _add_ = Function(self, o): return self.x + o\n"
        "    var _neg_ = Function(self): return -self.x\n"
        "    var _eq_ = Function(self, o): return o == self.x\n"
        "    var _lt_ = Function(self, o): return self.x < o\n"
        "class Derived(Base):\n    pass\n[Base, Derived]\n"));
    Handle base = List(vm, cls)[0], derived = List(vm, cls)[1];
    // applyCall: a class with keyword arguments, a Kirito function with keywords, a non-callable.
    Handle inst = rs.add(applyCall(vm, derived, std::vector<Handle>{vm.makeInt(5)}, std::vector<NamedArg>{{"y", vm.makeInt(9)}}));
    CHECK(Value(vm, inst).getAttr("y").asInt() == 9 && Value(vm, inst).getAttr("x").asInt() == 5);
    Handle f = rs.add(vm.runSource("Function(a, b = 2): return a * 10 + b\n"));
    CHECK(Value(vm, applyCall(vm, f, std::vector<Handle>{vm.makeInt(1)}, std::vector<NamedArg>{{"b", vm.makeInt(5)}})).asInt() == 15);
    CHECK(Value(vm, applyCall(vm, f, {}, std::vector<NamedArg>{{"a", vm.makeInt(3)}})).asInt() == 32);
    CHECK_THROWS_MSG(applyCall(vm, f, {}, std::vector<NamedArg>{{"c", vm.makeInt(3)}}), "unexpected keyword argument 'c'");
    CHECK_THROWS_MSG(applyCall(vm, vm.makeInt(1), {}, {}), "type 'Integer' is not callable");
    CHECK_THROWS_MSG(applyCall(vm, vm.makeInt(1), {}, std::vector<NamedArg>{{"a", vm.none()}}),
                     "type 'Integer' is not callable with keyword arguments");
    // applyBinaryOp / applyUnaryOp: user overloads, and the built-in semantics.
    CHECK(Value(vm, applyBinaryOp(vm, BinOp::Add, inst, vm.makeInt(1))).asInt() == 6);
    CHECK(Value(vm, applyUnaryOp(vm, UnOp::Neg, inst)).asInt() == -5);
    CHECK(applyUnaryOp(vm, UnOp::Not, vm.makeInt(0)) == vm.makeBool(true));
    CHECK(applyBinaryOp(vm, BinOp::In, vm.makeInt(2), rs.add(vm.runSource("[1, 2]\n"))) == vm.makeBool(true));
    CHECK(applyBinaryOp(vm, BinOp::NotIn, vm.makeInt(3), rs.add(vm.runSource("[1, 2]\n"))) == vm.makeBool(true));
    CHECK_THROWS_MSG(applyBinaryOp(vm, BinOp::Div, vm.makeInt(1), vm.makeInt(0)), "division by zero");
    // kiEquals / kiLessThan: Kirito's == and < as bool, overloads included.
    CHECK(kiEquals(vm, inst, vm.makeInt(5)) && !kiEquals(vm, inst, vm.makeInt(6)));
    CHECK(kiEquals(vm, vm.makeInt(1), vm.makeFloat(1.0)) && !kiEquals(vm, vm.makeInt(1), vm.makeString("1")));
    CHECK(kiLessThan(vm, inst, vm.makeInt(6)) && !kiLessThan(vm, vm.makeInt(2), vm.makeInt(1)));
    CHECK_THROWS_MSG(kiLessThan(vm, vm.makeInt(1), vm.makeString("a")), "type 'Integer' does not support the binary operator '<' with 'String'");
    // isInstanceOf / typeMatches: classes with inheritance, built-in type names, "Number", native type names.
    CHECK(isInstanceOf(vm, inst, derived) && isInstanceOf(vm, inst, base));
    Handle baseInst = rs.add(applyCall(vm, base, std::vector<Handle>{vm.makeInt(1)}, {}));
    CHECK(!isInstanceOf(vm, baseInst, derived) && !isInstanceOf(vm, vm.makeInt(1), base));
    CHECK(isInstanceOf(vm, vm.makeInt(1), rs.add(vm.runSource("Integer\n"))));
    CHECK(!isInstanceOf(vm, vm.makeFloat(1.0), rs.add(vm.runSource("Integer\n"))));
    CHECK(isInstanceOf(vm, vm.makeInt(1), rs.add(vm.makeString("Integer"))));
    CHECK(typeMatches(vm, vm.makeInt(1), "Integer") && typeMatches(vm, vm.makeInt(1), "Number"));
    CHECK(typeMatches(vm, vm.makeFloat(1.0), "Number") && !typeMatches(vm, vm.makeString("x"), "Number"));
    CHECK(typeMatches(vm, vm.makeString("x"), "") && !typeMatches(vm, vm.makeInt(1), "String"));
    CHECK(typeMatches(vm, inst, "Base") && typeMatches(vm, inst, "Derived") && !typeMatches(vm, baseInst, "Derived"));
    Handle plain = rs.add(vm.alloc(std::make_unique<Plain>()));
    CHECK(typeMatches(vm, plain, "Plain") && !typeMatches(vm, plain, "Base"));
    // inspectValue.
    CHECK(inspectValue(vm, f) == "function(a, b = ...)");
    CHECK(inspectValue(vm, base).rfind("class Base", 0) == 0);
    CHECK(inspectValue(vm, derived).rfind("class Derived(Base)", 0) == 0);
    // Naming helpers.
    CHECK(std::string(binOpMethod(BinOp::Add)) == "_add_" && std::string(binOpMethod(BinOp::FloorDiv)) == "_floordiv_");
    CHECK(std::string(binOpMethod(BinOp::Ge)) == "_ge_" && std::string(binOpMethod(BinOp::In)).empty());
    CHECK(std::string(unOpMethod(UnOp::Neg)) == "_neg_" && std::string(unOpMethod(UnOp::Not)) == "_not_");
    CHECK(isPrivateName("_x") && !isPrivateName("_x_") && !isPrivateName("x") && !isPrivateName("_") && isPrivateName("__a"));
    CHECK(classBareName("mod:Point") == "Point" && classBareName("Point") == "Point" && classBareName("a:b:C") == "C");
    CHECK(classBareName("") == "" && classBareName("mod:") == "");
    // The class value's own surface.
    const auto& cv = static_cast<const ClassValue&>(vm.arena().deref(derived));
    CHECK(cv.name == "Derived" && cv.hasBase && cv.base == base);
    CHECK(cv.findMethod(vm.arena(), "_add_") != nullptr && cv.findMethod(vm.arena(), "nope") == nullptr);
    const auto& iv = static_cast<const InstanceValue&>(vm.arena().deref(inst));
    CHECK(iv.cls == derived && iv.className == "Derived" && iv.findMethod(vm.arena(), "_lt_") != nullptr);
}

void argumentHelpers() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle s = rs.add(vm.makeString("text")), i = vm.makeInt(3), b = rs.add(Bytes(vm, std::string("\x01\x02", 2)));
    CHECK(argString(vm, s, "who") == "text" && argInt(vm, i, "who") == 3);
    CHECK_THROWS_MSG(argString(vm, i, "open"), "open expects a String, got 'Integer'");
    CHECK_THROWS_MSG(argInt(vm, s, "range"), "range expects an Integer, got 'String'");
    CHECK_THROWS_MSG(argInt(vm, vm.makeBool(true), "range"), "range expects an Integer, got 'Bool'");
    std::vector<Handle> two{i, i};
    requireArgs(two, 2, "pair");
    CHECK_THROWS_MSG(requireArgs(two, 3, "triple"), "triple() takes at least 3 positional argument(s) but 2 given");
    CHECK(argStringOrBytes(vm, s, "hash") == "text" && argStringOrBytes(vm, b, "hash") == std::string("\x01\x02", 2));
    CHECK_THROWS_MSG(argStringOrBytes(vm, i, "hash"), "hash expects a String or Bytes, got 'Integer'");
    // throwArgExpects: the one "expects" message a native module gives for its own kinds of argument.
    CHECK_THROWS_MSG(throwArgExpects("frob mode", "a Bool or None", vm.arena().deref(b)), "frob mode expects a Bool or None, got 'Bytes'");
    requireNoNulPath("plain/path.txt", "open");
    requireNoNulPath("", "open");
    CHECK_THROWS_MSG(requireNoNulPath(std::string("safe.txt\0.sh", 12), "open"), "open: embedded NUL byte in path");
    // toleranceSig: the shared compare signature, its defaults rooted in the scope given.
    std::vector<NativeParam> sig = toleranceSig(vm, rs);
    vm.collectGarbage();
    CHECK(sig.size() == 3 && sig[0].name == "other" && !sig[0].hasDefault);
    CHECK(sig[1].name == "reltol" && sig[1].annotation == "Float" && Value(vm, sig[1].defaultValue).asFloat() == 1e-9);
    CHECK(sig[2].name == "abstol" && Value(vm, sig[2].defaultValue).asFloat() == 0.0);
    // NativeParam constructors.
    NativeParam plain("x"), annotated("y", "Integer"), defaulted("z", "", vm.none());
    CHECK(plain.annotation.empty() && !plain.hasDefault && plain.defaultValue == Handle{});
    CHECK(annotated.annotation == "Integer" && !annotated.hasDefault);
    CHECK(defaulted.hasDefault && defaulted.defaultValue == vm.none() && defaulted.annotation.empty());
}

// sliceIndices against Python's slice semantics (the oracle: list(range(n))[start:stop:step]).
void sliceIndexResolution() {
    KiritoVM vm;
    RootScope rs(vm);
    auto idx = [&vm, &rs](int64_t len, std::optional<int64_t> a, std::optional<int64_t> b, std::optional<int64_t> c) {
        auto h = [&](std::optional<int64_t> x) { return x ? rs.add(vm.makeInt(*x)) : vm.none(); };
        std::string out;
        for (int64_t k : sliceIndices(vm, len, h(a), h(b), h(c))) out += std::to_string(k) + ",";
        return out;
    };
    const auto none = std::nullopt;
    CHECK(idx(5, none, none, none) == "0,1,2,3,4,");
    CHECK(idx(5, 1, 3, none) == "1,2,");
    CHECK(idx(5, -2, none, none) == "3,4,");
    CHECK(idx(5, none, -1, none) == "0,1,2,3,");
    CHECK(idx(5, none, none, -1) == "4,3,2,1,0,");
    CHECK(idx(5, none, none, 2) == "0,2,4,");
    CHECK(idx(5, 4, 0, -2) == "4,2,");
    CHECK(idx(5, -100, 100, none) == "0,1,2,3,4,");
    CHECK(idx(5, 100, -100, -1) == "4,3,2,1,0,");
    CHECK(idx(5, 3, 1, none).empty() && idx(5, 1, 3, -1).empty());
    CHECK(idx(0, none, none, none).empty() && idx(0, none, none, -1).empty());
    CHECK(idx(5, none, none, std::numeric_limits<int64_t>::max()) == "0,");
    CHECK(idx(5, none, none, std::numeric_limits<int64_t>::min()) == "4,");
    CHECK(idx(5, std::numeric_limits<int64_t>::min(), std::numeric_limits<int64_t>::max(), none) == "0,1,2,3,4,");
    CHECK_THROWS_MSG(idx(5, none, none, 0), "slice step cannot be zero");
    CHECK_THROWS_MSG(sliceIndices(vm, 5, rs.add(vm.makeString("a")), vm.none(), vm.none()), "slice indices must be Integer or None");
    CHECK_THROWS_MSG(sliceIndices(vm, 5, vm.none(), vm.none(), rs.add(vm.makeFloat(1.0))), "slice indices must be Integer or None");
    // sliceByValue forwards a Slice key to slice(); any other key is not its business.
    Handle list = rs.add(vm.runSource("[0, 1, 2, 3, 4]\n"));
    Handle slice = rs.add(vm.alloc(std::make_unique<SliceVal>(vm.makeInt(1), vm.none(), vm.makeInt(2))));
    std::optional<Handle> sliced = sliceByValue(vm, vm.arena().deref(list), slice);
    CHECK(sliced && vm.stringify(*sliced) == "[1, 3]");
    CHECK(!sliceByValue(vm, vm.arena().deref(list), vm.makeInt(1)));
    const auto& sv = static_cast<const SliceVal&>(vm.arena().deref(slice));
    CHECK(sv.startH() == vm.makeInt(1) && sv.stopH() == vm.none() && sv.stepH() == vm.makeInt(2));
    CHECK(vm.stringify(slice) == "slice(1, None, 2)");
}

}  // namespace

int main() {
    nativeFunctionShapes();
    nativeFunctionMisuse();
    makeMethodBinding();
    makeMethodRootsItsFreshCaptures();
    applyCallHidesLeadingArguments();
    lazyIteratorRegistersItsOwnBuffer();
    moduleValueRefusesAnEmptyOrStaleHandle();
    modulesFromCpp();
    nativeClassDefaults();
    lazyIteration();
    nativeSerialization();
    nativeLength();
    moduleState();
    classesFromCpp();
    stopIterationTest();
    keywordSlotBinding();
    hashableNativeKeys();
    manualListMutation();
    runtimeHelpers();
    argumentHelpers();
    sliceIndexResolution();
    return RUN_TESTS();
}
