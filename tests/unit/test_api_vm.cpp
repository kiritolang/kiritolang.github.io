// The KiritoVM and KiritoDispatcher surface of the C++ embedding API (docs/pages/11-cpp-api.md, sections 2, 13
// and 15): running code (runSource / runRepl / evalIn / stringify), building scalars, scopes and arguments,
// registering globals and modules, the class and deserializer registries, GC control and statistics, the call
// limits, the diagnostics getters, several VMs on one thread, and the settings a dispatcher forwards.
// Why C++ and not a .ki golden: every check here calls a C++ member of KiritoVM or KiritoDispatcher, or reads a
// C++-only result of one (a Handle, a KiritoError field, a GC counter). Kirito code has none of these names;
// runSource is used only to create the Kirito-side state those members are checked against.

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

int64_t intOf(KiritoVM& vm, Handle h) { return Value(vm, h).asInt("test"); }

std::string strOf(KiritoVM& vm, Handle h) { return vm.stringify(h); }

KiritoError errorFrom(KiritoVM& vm, std::string_view src, std::string_view chunk = "<main>") {
    try {
        vm.runSource(src, chunk);
    } catch (const KiritoError& e) {
        return e;
    }
    return KiritoError("no error");
}

const EnvValue& envOf(KiritoVM& vm, Handle h) { return static_cast<const EnvValue&>(vm.arena().deref(h)); }

// ---- running code ---------------------------------------------------------------------------------------
void runSourceContract() {
    KiritoVM vm;
    CHECK(intOf(vm, vm.runSource("1 + 2\n")) == 3);                              // value of the last expression
    CHECK(vm.runSource("var a = 5\n") == vm.none());                             // a statement: None
    CHECK(vm.runSource("") == vm.none());                                        // empty source: None
    CHECK(vm.runSource("# only a comment\n") == vm.none());
    // A fresh module scope per call: the name of an earlier call is unknown, a compile-time error.
    CHECK_THROWS_MSG(vm.runSource("a\n"), "name 'a' is not defined");

    // A syntax error carries the chunk name and a 1-based position.
    KiritoError syn = errorFrom(vm, "var ok = 1\nvar = 2\n", "conf.ki");
    CHECK(syn.file == "conf.ki");
    CHECK(syn.span.line == 2);
    CHECK(syn.value == Handle{});

    // An uncaught Kirito throw becomes a KiritoError "uncaught exception: <value>" that keeps span, file and
    // the traceback, innermost frame first.
    KiritoError un = errorFrom(vm, "var f = Function():\n    throw 42\nvar g = Function():\n    f()\ng()\n", "job.ki");
    CHECK(un.message() == "uncaught exception: 42");
    CHECK(std::string(un.what()) == "uncaught exception: 42");
    CHECK(un.file == "job.ki");
    CHECK(un.span.line == 2);
    CHECK(un.value == Handle{});
    CHECK(un.traceback.size() == 3);
    if (un.traceback.size() == 3) {
        CHECK(un.traceback[0].function == "f" && un.traceback[0].line == 2 && un.traceback[0].file == "job.ki");
        CHECK(un.traceback[1].function == "g" && un.traceback[1].line == 4);
        CHECK(un.traceback[2].function == "<module>" && un.traceback[2].line == 5);
    }
    // An uncaught throw of a value whose _str_ fails still reports, with the failure inside the text.
    KiritoError bad = errorFrom(vm, "class B:\n    var _str_ = Function(self): return 1 // 0\nthrow B()\n");
    CHECK(bad.message().find("uncaught exception: <B object> (its _str_ failed: ") == 0);

    // A runtime error from the C++ side keeps the chunk name too.
    KiritoError rt = errorFrom(vm, "var x = 1\nx // 0\n", "calc.ki");
    CHECK(rt.file == "calc.ki" && rt.span.line == 2);
    CHECK(rt.message().find("division by zero") != std::string::npos);
    // The VM is usable after every error above.
    CHECK(intOf(vm, vm.runSource("40 + 2\n")) == 42);
}

void nativeExceptionsPassThrough() {
    KiritoVM vm;
    // Any std::exception from a native function passes through runSource unchanged (doc, section 4).
    vm.registerGlobal("boom", vm.alloc(std::make_unique<NativeFunction>(
        "boom", [](KiritoVM&, std::span<const Handle>) -> Handle { throw std::runtime_error("native boom"); })));
    bool sawRuntime = false;
    try {
        vm.runSource("boom()\n");
    } catch (const KiritoError&) {
        sawRuntime = false;
    } catch (const std::runtime_error& e) {
        sawRuntime = std::string(e.what()) == "native boom";
    }
    CHECK(sawRuntime);
    // Kirito code catches it as a String carrying what().
    CHECK(strOf(vm, vm.runSource("var r = \"\"\ntry:\n    boom()\ncatch String as e:\n    r = \"failed: \" + e\nr\n"))
          == "failed: native boom");
    // A KiritoThrow of a Kirito value from C++ reaches a typed catch.
    Handle cls = vm.runSource("class Oops:\n    var _init_ = Function(self, n): self.n = n\nOops\n");
    vm.registerGlobal("Oops", cls);
    vm.registerGlobal("raise", vm.alloc(std::make_unique<NativeFunction>(
        "raise", [](KiritoVM& v, std::span<const Handle>) -> Handle {
            Value inst = Value(v, v.runSource("Oops(7)\n"));
            RootScope rs(v);
            rs.add(inst.handle());
            throw KiritoThrow(inst.handle());
        })));
    CHECK(intOf(vm, vm.runSource("var n = 0\ntry:\n    raise()\ncatch Oops as e:\n    n = e.n\nn\n")) == 7);
}

void runReplContract() {
    KiritoVM vm;
    CHECK(vm.runRepl("var total = 10\n") == vm.none());
    CHECK(intOf(vm, vm.runRepl("total = total + 5\ntotal\n")) == 15);
    // A closure from an earlier line still sees the binding.
    vm.runRepl("var bump = Function(): total = total + 1\n");
    vm.runRepl("bump()\n");
    CHECK(intOf(vm, vm.runRepl("total\n")) == 16);
    // The REPL scope is separate from runSource's fresh scopes.
    CHECK_THROWS_MSG(vm.runSource("total\n"), "name 'total' is not defined");
    // An error leaves the persistent scope usable and its bindings intact.
    CHECK_THROWS_MSG(vm.runRepl("total // 0\n"), "division by zero");
    CHECK(intOf(vm, vm.runRepl("total\n")) == 16);
    // REPL code runs as the main file.
    CHECK(strOf(vm, vm.runRepl("argmain\n")) == "True");
}

void evalInContract() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle scope = rs.add(vm.newModuleScope());
    vm.evalIn("var width = 640\nvar height = width // 2\n", scope, "settings.ki", true);
    const Handle* height = envOf(vm, scope).findLocal("height");
    CHECK(height && intOf(vm, *height) == 320);
    // A second evalIn into the same scope sees the earlier names.
    CHECK(intOf(vm, vm.evalIn("width + height\n", scope, "settings.ki", true)) == 960);
    // An error is attributed to the given chunk name.
    try {
        vm.evalIn("var z = 1\nz // 0\n", scope, "settings.ki", true);
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(e.file == "settings.ki" && e.span.line == 2);
    }
    // A plain child scope of global (newScope) works too, without indexing.
    Handle child = rs.add(vm.newScope(vm.global()));
    CHECK(intOf(vm, vm.evalIn("var q = 3\nq * 3\n", child)) == 9);
    CHECK(envOf(vm, child).findLocal("q") != nullptr);
    // moduleName qualifies the classes the source defines, as an imported module's are: the class registers as
    // `geo:Point`, not as a bare `Point`; without it the bare name registers.
    Handle geoScope = rs.add(vm.newModuleScope(false));
    Handle geoPoint = rs.add(vm.evalIn("class Point:\n    var x = 1\nPoint\n", geoScope, "geo.ki", true, "geo"));
    const Handle* qualified = vm.findClass("geo:Point");
    CHECK(qualified && *qualified == geoPoint);
    CHECK(vm.findClass("Point") == nullptr);
    Handle bareScope = rs.add(vm.newModuleScope(false));
    Handle barePoint = rs.add(vm.evalIn("class Point:\n    var x = 2\nPoint\n", bareScope, "bare.ki", true));
    const Handle* bare = vm.findClass("Point");
    CHECK(bare && *bare == barePoint && *vm.findClass("geo:Point") == geoPoint);
    // A stale scope handle is detected.
    Handle gone;
    {
        RootScope inner(vm);
        gone = vm.newModuleScope();
    }
    vm.collectGarbage();
    CHECK_THROWS_MSG(vm.evalIn("1\n", gone), "dangling handle");
}

// evalIn reads its scope as an EnvValue. A handle of any other kind used to be cast blindly (undefined
// behaviour: a read of the wrong object type); it must be a clear error instead.
void evalInRejectsANonScopeHandle() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle notScope = rs.add(vm.makeInt(500));
    CHECK_THROWS_MSG(vm.evalIn("1\n", notScope), "evalIn: expected a scope (global(), newScope or newModuleScope), got 'Integer'");
    Handle list = rs.add(vm.runSource("[1]\n"));
    CHECK_THROWS_MSG(vm.evalIn("1\n", list), "got 'List'");
    // newScope's parent is checked the same way: a scope whose parent is not a scope would be read blindly
    // by every lookup through it.
    CHECK_THROWS_MSG(vm.newScope(notScope), "newScope: expected a scope (global(), newScope or newModuleScope), got 'Integer'");
    CHECK(intOf(vm, vm.evalIn("2\n", rs.add(vm.newScope(vm.global())))) == 2);
}

// evalIn resolves a name where the run time finds it: the scope it is given, then each parent of that scope up to
// global (it used to resolve only the given scope's own names and global's, so a name bound in a newScope parent
// was a compile-time "not defined"). A name found in a parent stays a by-name read, so a later rebinding of it, or a
// name the parent gains after the code was compiled, is what the code sees; it shadows a builtin, and the slot-
// addressed reads of the code's own nested scopes stay exact. Under a collection at every allocation.
// (Why C++: newScope, evalIn and EnvValue::define are the embedding API; a Kirito program cannot build a scope chain.)
void evalInSeesTheWholeParentChain() {
    KiritoVM vm;
    vm.setGcThreshold(1);
    RootScope rs(vm);
    auto define = [&vm](Handle scope, const std::string& name, Handle value) {
        static_cast<EnvValue&>(vm.arena().deref(scope)).define(vm.arena(), name, value);
    };
    auto run = [&vm](std::string_view src, Handle scope, bool indexed = false) {
        return vm.stringify(vm.evalIn(src, scope, "chain.ki", indexed));
    };
    // global <- far <- middle <- near <- scope: one, two and three levels above the scope evalIn runs in.
    Handle far = rs.add(vm.newScope(vm.global()));
    Handle middle = rs.add(vm.newScope(far));
    Handle near = rs.add(vm.newScope(middle));
    Handle scope = rs.add(vm.newScope(near));
    define(far, "a", vm.makeString("far a"));
    define(middle, "b", vm.makeString("middle b"));
    define(near, "c", vm.makeString("near c"));
    define(far, "s", vm.makeString("far s"));
    define(near, "s", vm.makeString("near s"));          // the nearer binding wins
    define(middle, "len", vm.makeString("middle len"));  // a parent's binding shadows the builtin
    CHECK(run("[a, b, c, s, len]", scope) == "['far a', 'middle b', 'near c', 'near s', 'middle len']");
    CHECK(run("len", rs.add(vm.newScope(vm.global()))) == "<function len>");   // elsewhere the builtin
    // The scope's own binding shadows every parent; a `var` in the scope binds there, not in a parent.
    Handle own = rs.add(vm.newScope(near));
    CHECK(run("var s = \"own s\"\n[s, c]", own) == "['own s', 'near c']");
    CHECK(static_cast<const EnvValue&>(vm.arena().deref(near)).findLocal("s") != nullptr &&
          vm.stringify(*static_cast<const EnvValue&>(vm.arena().deref(near)).findLocal("s")) == "near s");

    // Nested functions: their own captured names are slot reads at depth 1..3 (x, y, the module's top), next to
    // by-name reads of the parents' names; indexed (a module scope) and not.
    const std::string nested =
        "var top = 10\n"
        "var outer = Function(x):\n"
        "    var mid = Function(y):\n"
        "        var inner = Function(z):\n"
        "            return [a, b, c, top, x, y, z, s]\n"
        "        return inner\n"
        "    return mid\n"
        "outer(1)(2)(3)\n";
    CHECK(run(nested, rs.add(vm.newScope(near)), true) == "['far a', 'middle b', 'near c', 10, 1, 2, 3, 'near s']");
    CHECK(run(nested, rs.add(vm.newScope(near)), false) == "['far a', 'middle b', 'near c', 10, 1, 2, 3, 'near s']");
    // A local of the code shadows a parent's name of the same name, at every depth.
    CHECK(run("var f = Function(c):\n    var g = Function(): return c\n    return g()\nf(\"param c\")", scope) ==
          "param c");
    // An InlineFunction (and an inlined Function) reads a by-name binding as the call would, with inlining on and off
    // alike: a parent's name, a name bound in a non-module eval scope itself, an embedder global. It used to be
    // refused with inlining on ("cannot inline InlineFunction 'tag'"), and only with inlining on.
    const std::string inlineTag = "var tag = InlineFunction(k):\n    var sep = \" \"\n    return k + sep + c\n"
                                  "var plain = Function(k): return k + \"/\" + c\n"
                                  "[tag(\"with\"), plain(\"p\"), List(map(Function(x): return x + c, [\"m\"]))]";
    Handle withOwnC = rs.add(vm.newScope(vm.global()));
    define(withOwnC, "c", vm.makeString("own c"));
    vm.registerGlobal("embedderC", vm.makeString("global c"));
    for (bool inlining : {true, false}) {
        vm.setInliningEnabled(inlining);
        CHECK(run(inlineTag, rs.add(vm.newScope(near))) == "['with near c', 'p/near c', ['mnear c']]");
        CHECK(run(inlineTag, withOwnC) == "['with own c', 'p/own c', ['mown c']]");
        CHECK(run(inlineTag, withOwnC, true) == "['with own c', 'p/own c', ['mown c']]");   // indexed: a capture
        CHECK(run("var g = InlineFunction(): return embedderC\ng()", rs.add(vm.newScope(near))) == "global c");
        // A rebinding between two inlined calls is seen by the second, as by a call.
        CHECK(run("var get = InlineFunction(): return c\nvar first = get()\nc = \"changed\"\n[first, get()]",
                  rs.add(vm.newScope(withOwnC))) == "['own c', 'changed']");
        define(withOwnC, "c", vm.makeString("own c"));
        // A name bound nowhere is the compile error; one not yet bound when the body runs, the run-time error, alike.
        CHECK_THROWS_MSG(run("var get = InlineFunction(): return later\nget()", rs.add(vm.newScope(near))),
                         "name 'later' is not defined");
        CHECK(intOf(vm, vm.evalIn("var get = InlineFunction(): return early\nvar early = 5\nget()",
                                  rs.add(vm.newScope(vm.global())))) == 5);
        CHECK_THROWS_MSG(vm.evalIn("var get = InlineFunction(): return early\nvar r = get()\nvar early = 5\nr",
                                   rs.add(vm.newScope(vm.global()))), "name 'early' is not defined");
    }
    vm.setInliningEnabled(true);

    // A function compiled against the chain reads its parent names when it runs: a later rebinding of one in the
    // parent is seen, also after the parents gained names (appended after the code was compiled).
    Handle reader = rs.add(vm.evalIn("Function(): return [a, b, c]", scope));
    define(middle, "b", vm.makeString("middle b2"));
    define(far, "late1", vm.makeInt(1));
    define(middle, "late2", vm.makeInt(2));
    define(near, "late3", vm.makeInt(3));
    CHECK(vm.stringify(Value(vm, reader).call({})) == "['far a', 'middle b2', 'near c']");
    // A name the chain gains after compiling is seen by code compiled afterwards; before, it was an error.
    CHECK_THROWS_MSG(run("later", scope), "name 'later' is not defined");
    define(far, "later", vm.makeString("added"));
    CHECK(run("[later, late1 + late2 + late3]", scope) == "['added', 6]");

    // An assignment rebinds the parent's binding in place; it does not create one in the scope.
    run("b = \"rebound\"\nc = 33", scope);
    CHECK(vm.stringify(*static_cast<const EnvValue&>(vm.arena().deref(middle)).findLocal("b")) == "rebound");
    CHECK(vm.stringify(*static_cast<const EnvValue&>(vm.arena().deref(near)).findLocal("c")) == "33");
    CHECK(static_cast<const EnvValue&>(vm.arena().deref(scope)).findLocal("b") == nullptr);
    CHECK(vm.stringify(Value(vm, reader).call({})) == "['far a', 'rebound', 33]");

    // An annotation may name a class a parent binds; a parent name that is not a class is refused, as a global is.
    Handle shapeClass = rs.add(vm.evalIn("class Shape:\n    var n = 1\nShape\n", rs.add(vm.newModuleScope(false))));
    define(middle, "Shape", shapeClass);
    CHECK(run("var area = Function(x: Shape) -> Integer: return x.n\narea(Shape())", scope) == "1");
    CHECK_THROWS_MSG(run("var f = Function(x: b): return x\n1", scope), "unknown type 'b' in annotation");

    // Nothing on the chain: still the compile-time error, naming the name and where.
    try {
        vm.evalIn("var ok = 1\nnowhere + ok", scope, "chain.ki");
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(std::string(e.what()) == "name 'nowhere' is not defined" && e.file == "chain.ki" && e.span.line == 2);
    }
    // The module and REPL scopes (children of global) resolve as before.
    CHECK(intOf(vm, vm.runSource("var q = 4\nq * len([1, 2])\n")) == 8);
    vm.setGcThreshold(100000);
}

void stringifyContract() {
    KiritoVM vm;
    CHECK(strOf(vm, vm.makeString("plain")) == "plain");                    // top level: raw text
    CHECK(strOf(vm, vm.runSource("[\"a\", 1, 2.5, None, True]\n")) == "['a', 1, 2.5, None, True]");
    CHECK(strOf(vm, vm.ellipsis()) == "...");
    CHECK(strOf(vm, vm.none()) == "None");
    // A cyclic List prints its back reference as [...].
    CHECK(strOf(vm, vm.runSource("var l = [1]\nl.append(l)\nl\n")) == "[1, [...]]");
    // Bad handles: out-of-range slot, the Handle{} sentinel, a stale generation.
    CHECK_THROWS_MSG(vm.stringify(Handle{0xFFFFFFF0u, 1}), "dangling handle (slot out of range)");
    CHECK_THROWS_MSG(vm.stringify(Handle{}), "dangling handle (stale generation)");
    Handle gone = vm.makeFloat(1.5);
    vm.collectGarbage();
    CHECK_THROWS_MSG(vm.stringify(gone), "dangling handle (stale generation)");
    // A _str_ that throws a value propagates as that KiritoThrow.
    RootScope rs(vm);
    Handle s = rs.add(vm.runSource("class S:\n    var _str_ = Function(self): throw \"no\"\nS()\n"));
    bool threwValue = false;
    try {
        vm.stringify(s);
    } catch (const KiritoError&) {
    } catch (const KiritoThrow& t) {
        threwValue = Value(vm, t.value).asStringRef() == "no";
    }
    CHECK(threwValue);
}

// ---- building values ------------------------------------------------------------------------------------
void scalarConstruction() {
    KiritoVM vm;
    // -256..256 are interned; outside that range each call makes a new object.
    CHECK(vm.makeInt(-256) == vm.makeInt(-256));
    CHECK(vm.makeInt(256) == vm.makeInt(256));
    CHECK(vm.makeInt(0) == vm.makeInt(0));
    {
        RootScope rs(vm);
        Handle a = rs.add(vm.makeInt(257)), b = rs.add(vm.makeInt(257));
        CHECK(a != b && Value(vm, a) == Value(vm, b));
        Handle c = rs.add(vm.makeInt(-257)), d = rs.add(vm.makeInt(-257));
        CHECK(c != d);
    }
    const int64_t lo = std::numeric_limits<int64_t>::min(), hi = std::numeric_limits<int64_t>::max();
    CHECK(intOf(vm, vm.makeInt(lo)) == lo);
    CHECK(intOf(vm, vm.makeInt(hi)) == hi);
    CHECK(strOf(vm, vm.makeInt(lo)) == "-9223372036854775808");
    // Floats keep every IEEE value: -0.0, the infinities, NaN, the subnormals.
    CHECK(strOf(vm, vm.makeFloat(-0.0)) == "-0.0");
    CHECK(strOf(vm, vm.makeFloat(std::numeric_limits<double>::infinity())) == "inf");
    CHECK(strOf(vm, vm.makeFloat(-std::numeric_limits<double>::infinity())) == "-inf");
    CHECK(strOf(vm, vm.makeFloat(std::numeric_limits<double>::quiet_NaN())) == "nan");
    CHECK(Value(vm, vm.makeFloat(std::numeric_limits<double>::denorm_min())).asFloat() ==
          std::numeric_limits<double>::denorm_min());
    CHECK(strOf(vm, vm.makeFloat(2.0)) == "2.0");
    {   // Floats are never interned.
        RootScope rs(vm);
        CHECK(rs.add(vm.makeFloat(1.0)) != rs.add(vm.makeFloat(1.0)));
    }
    // Strings are byte-exact: an embedded NUL and the empty string survive.
    const std::string withNul("a\0b", 3);
    CHECK(Value(vm, vm.makeString(withNul)).asStringRef() == withNul);
    CHECK(Value(vm, vm.makeString("")).asStringRef().empty());
    CHECK(Value(vm, vm.makeString(withNul)).len() == 3);
    // Bool, None, Ellipsis and the internal undefined marker are interned singletons.
    CHECK(vm.makeBool(true) == vm.makeBool(true) && vm.makeBool(false) == vm.makeBool(false));
    CHECK(vm.makeBool(true) != vm.makeBool(false));
    CHECK(vm.none() == vm.runSource("None\n"));
    CHECK(vm.makeBool(true) == vm.runSource("True\n"));
    CHECK(vm.arena().deref(vm.ellipsis()).kind() == ValueKind::Ellipsis);
    CHECK(vm.ellipsis() == vm.runSource("...\n"));
    CHECK(vm.undefined() != vm.none() && vm.undefined() != Handle{});
    // The singletons survive any number of collections.
    vm.collectGarbage();
    vm.minorCollect();
    CHECK(strOf(vm, vm.none()) == "None" && strOf(vm, vm.makeBool(false)) == "False");
    CHECK(intOf(vm, vm.makeInt(-256)) == -256);
}

void scopesAndArguments() {
    KiritoVM vm;
    RootScope rs(vm);
    // global() holds the built-ins and every registerGlobal name.
    CHECK(envOf(vm, vm.global()).findLocal("len") != nullptr);
    CHECK(!envOf(vm, vm.global()).hasParent());
    vm.registerGlobal("answer", vm.makeInt(42));
    const Handle* answer = envOf(vm, vm.global()).findLocal("answer");
    CHECK(answer && intOf(vm, *answer) == 42);
    // newScope links to its parent.
    Handle s = rs.add(vm.newScope(vm.global()));
    CHECK(envOf(vm, s).hasParent() && envOf(vm, s).parent() == vm.global());
    CHECK(envOf(vm, s).size() == 0);
    // newModuleScope binds arglist and argmain; an imported (isMain false) scope gets an empty arglist.
    vm.setArgs({"one", std::string("t\0o", 3), ""});
    Handle mainScope = rs.add(vm.newModuleScope(true));
    Handle modScope = rs.add(vm.newModuleScope(false));
    const Handle* mainArgs = envOf(vm, mainScope).findLocal("arglist");
    const Handle* mainFlag = envOf(vm, mainScope).findLocal("argmain");
    CHECK(mainArgs && mainFlag && *mainFlag == vm.makeBool(true));
    if (mainArgs) {
        List args(vm, *mainArgs);
        CHECK(args.size() == 3);
        CHECK(args[0].asStringRef() == "one");
        CHECK(args[1].asStringRef() == std::string("t\0o", 3));
        CHECK(args[2].asStringRef().empty());
    }
    const Handle* modArgs = envOf(vm, modScope).findLocal("arglist");
    const Handle* modFlag = envOf(vm, modScope).findLocal("argmain");
    CHECK(modArgs && List(vm, *modArgs).empty());
    CHECK(modFlag && *modFlag == vm.makeBool(false));
    // runSource sees the arguments; a later setArgs replaces them for later scopes only.
    CHECK(strOf(vm, vm.runSource("arglist\n")) == "['one', 't\\x00o', '']");
    vm.setArgs({});
    CHECK(strOf(vm, vm.runSource("arglist\n")) == "[]");
    if (mainArgs) CHECK(List(vm, *mainArgs).size() == 3);
    // The arguments stay alive across collections without any embedder root.
    vm.setArgs({"keep"});
    vm.collectGarbage();
    CHECK(strOf(vm, vm.runSource("arglist\n")) == "['keep']");
    // Arguments are Strings, so they must be UTF-8: the error names the argument (counted from 1) and the byte. The
    // arguments set before stay.
    CHECK_THROWS_MSG(vm.setArgs({"fine", "caf\xc3"}),
                     "'utf-8' codec can't decode command-line argument 2 at byte 3: invalid UTF-8 byte sequence");
    CHECK_THROWS_MSG(vm.setArgs({"\xff"}), "command-line argument 1 at byte 0");
    CHECK(strOf(vm, vm.runSource("arglist\n")) == "['keep']");
    vm.setArgs({"caf\xc3\xa9", "\xf0\x9f\x98\x80"});
    CHECK(strOf(vm, vm.runSource("List(map(len, arglist))\n")) == "[4, 1]");
}

// ---- registering ----------------------------------------------------------------------------------------
void registerGlobalContract() {
    KiritoVM vm;
    vm.registerGlobal("greeting", Value(vm, "hi"));
    CHECK(strOf(vm, vm.runSource("greeting\n")) == "hi");
    // Re-registering replaces the value.
    vm.registerGlobal("greeting", Value(vm, "hello"));
    CHECK(strOf(vm, vm.runSource("greeting\n")) == "hello");
    // A global keeps its value alive: no embedder root needed.
    vm.registerGlobal("big", vm.makeString(std::string(1000, 'x')));
    vm.setGcThreshold(1);
    vm.runSource("var t = []\nfor i in range(50):\n    t.append(String(i))\n");
    vm.collectGarbage();
    CHECK(Value(vm, vm.runSource("big\n")).len() == 1000);
    // Replacing a built-in affects only this VM.
    vm.registerGlobal("len", Value(vm, 7));
    CHECK(intOf(vm, vm.runSource("len\n")) == 7);
    KiritoVM other;
    CHECK(intOf(other, other.runSource("len([1, 2])\n")) == 2);
    CHECK_THROWS_MSG(other.runSource("greeting\n"), "name 'greeting' is not defined");
}

struct CountingModule : NativeModule {
    static inline int setups = 0;   // test-local counter; reset by each test that reads it
    std::string tag;
    explicit CountingModule(std::string t = "first") : tag(std::move(t)) {}
    std::string name() const override { return "counting"; }
    void setup(ModuleBuilder& m) override {
        ++setups;
        m.value("tag", Value(m.vm(), tag));
        m.fn("twice", {{"x", "Integer"}}, "Integer", [](KiritoVM& v, std::span<const Handle> a) -> Handle {
            return Value(v, Args(v, a, "twice").at(0).asInt("x") * 2);
        });
    }
};
struct ReplacementModule : NativeModule {
    std::string name() const override { return "counting"; }
    void setup(ModuleBuilder& m) override { m.value("tag", Value(m.vm(), "second")); }
};

void moduleRegistration() {
    {   // install<T>: setup runs lazily, once per VM, on the first import; the module is cached.
        KiritoVM vm;
        CountingModule::setups = 0;
        vm.install<CountingModule>();
        CHECK(CountingModule::setups == 0);
        CHECK(intOf(vm, vm.runSource("import(\"counting\").twice(21)\n")) == 42);
        CHECK(intOf(vm, vm.runSource("import(\"counting\").twice(x=5)\n")) == 10);
        CHECK(CountingModule::setups == 1);
        CHECK(vm.importModule("counting") == vm.importModule("counting"));
        CHECK(CountingModule::setups == 1);
        KiritoVM second;                                  // each VM sets its module up again
        second.install<CountingModule>();
        second.importModule("counting");
        CHECK(CountingModule::setups == 2);
    }
    {   // A later install with the same name replaces the module before its first import ...
        KiritoVM vm;
        vm.install<CountingModule>();
        vm.install<ReplacementModule>();
        CHECK(strOf(vm, vm.runSource("import(\"counting\").tag\n")) == "second");
        // ... but not after it.
        vm.install<CountingModule>();
        CHECK(strOf(vm, vm.runSource("import(\"counting\").tag\n")) == "second");
    }
    {   // registerModule: the factory runs on first import; a throwing factory is not cached.
        KiritoVM vm;
        int calls = 0;
        bool fail = true;
        vm.registerModule("flaky", [&calls, &fail](KiritoVM& v) -> Handle {
            ++calls;
            if (fail) throw KiritoError("flaky: not ready");
            Handle h = v.alloc(std::make_unique<ModuleValue>("flaky"));
            RootScope rs(v);
            rs.add(h);
            static_cast<ModuleValue&>(v.arena().deref(h)).setMember(v.arena(), "ok", v.makeBool(true));
            return h;
        });
        CHECK_THROWS_MSG(vm.runSource("import(\"flaky\")\n"), "flaky: not ready");
        fail = false;
        CHECK(strOf(vm, vm.runSource("import(\"flaky\").ok\n")) == "True");
        vm.runSource("import(\"flaky\")\n");
        CHECK(calls == 2);
        // Replacing a built-in module before its first import disables it (doc, section 2).
        vm.registerModule("sys", [](KiritoVM&) -> Handle { throw KiritoError("module 'sys' is disabled in this application"); });
        CHECK_THROWS_MSG(vm.runSource("import(\"sys\")\n"), "module 'sys' is disabled in this application");
        CHECK_THROWS_MSG(vm.importModule("sys"), "module 'sys' is disabled in this application");
    }
    {   // A factory must return a module: anything else is reported, naming the module, and not cached.
        KiritoVM vm;
        vm.registerModule("dictmod", [](KiritoVM& v) -> Handle { return v.runSource("{\"a\": 1}\n"); });
        vm.registerModule("intmod", [](KiritoVM& v) -> Handle { return v.makeInt(7); });
        vm.registerModule("nonemod", [](KiritoVM& v) -> Handle { return v.none(); });
        vm.registerModule("emptymod", [](KiritoVM&) -> Handle { return Handle{}; });
        vm.registerModule("stalemod", [](KiritoVM& v) -> Handle {
            Handle gone = v.makeString("about to be collected");
            v.collectGarbage();
            return gone;
        });
        vm.registerModule("classmod", [](KiritoVM& v) -> Handle { return v.runSource("class C:\n    var x = 1\nC\n"); });
        CHECK_THROWS_MSG(vm.importModule("dictmod"), "module 'dictmod': its registered factory returned a value of type 'Dict', not a module");
        CHECK_THROWS_MSG(vm.importModule("intmod"), "module 'intmod': its registered factory returned a value of type 'Integer', not a module");
        CHECK_THROWS_MSG(vm.importModule("nonemod"), "module 'nonemod': its registered factory returned a value of type 'None', not a module");
        CHECK_THROWS_MSG(vm.importModule("classmod"), "module 'classmod': its registered factory returned a value of type 'C', not a module");
        CHECK_THROWS_MSG(vm.importModule("emptymod"), "module 'emptymod': its registered factory returned an empty or stale Handle");
        CHECK_THROWS_MSG(vm.importModule("stalemod"), "module 'stalemod': its registered factory returned an empty or stale Handle");
        CHECK_THROWS_MSG(vm.runSource("import(\"dictmod\")\n"), "module 'dictmod': its registered factory returned a value of type 'Dict'");
        // Not cached: a corrected registration is used by the next import.
        vm.registerModule("dictmod", [](KiritoVM& v) -> Handle { return v.importModule("math"); });
        CHECK(intOf(vm, vm.runSource("import(\"dictmod\").floor(2.5)\n")) == 2);
    }
    {   // importModule: unknown names, the module value, the standard library.
        KiritoVM vm;
        CHECK_THROWS_MSG(vm.importModule("nope_not_here"), "no module named 'nope_not_here'");
        Handle math = vm.importModule("math");
        CHECK(vm.arena().deref(math).kind() == ValueKind::Module);
        CHECK(static_cast<const ModuleValue&>(vm.arena().deref(math)).name() == "math");
        CHECK(strOf(vm, Value(vm, math).getAttr("sqrt").call({16})) == "4.0");
        // A bare VM has no `parallel`: only a dispatcher provides it.
        CHECK_THROWS_MSG(vm.importModule("parallel"), "no module named 'parallel'");
    }
}

void sourceModules() {
    KiritoVM vm;
    {
        std::string src = "var double = Function(x):\n    return x * 2\nvar _hidden = 1\nvar _shown_ = 2\nvar plain = 3\n";
        vm.registerSourceModule("mymod", src);
        src.assign(src.size(), '#');                          // the VM keeps its own copy
    }
    CHECK(intOf(vm, vm.runSource("import(\"mymod\").double(21)\n")) == 42);
    Handle mod = vm.importModule("mymod");
    const auto& mv = static_cast<const ModuleValue&>(vm.arena().deref(mod));
    CHECK(mv.isLive() && mv.members.empty());                // a source module reads its scope live
    CHECK(mv.member(vm, "double") && mv.member(vm, "plain") && mv.member(vm, "_shown_"));
    CHECK(!mv.member(vm, "_hidden"));                        // private: one leading underscore, no trailing one
    CHECK(!mv.member(vm, "arglist") && !mv.member(vm, "argmain"));
    CHECK(mv.memberList(vm).size() == 3);
    // Live: a module function that rebinds a variable is seen through the module; an assignment from outside
    // throws (Why C++: member/memberList are C++ accessors; the Kirito side is tested by the module goldens).
    vm.registerSourceModule("counter", "var n = 0\nvar bump = Function():\n    n = n + 1\n");
    Handle counter = vm.importModule("counter");
    CHECK(intOf(vm, vm.runSource("var c = import(\"counter\")\nc.bump()\nc.bump()\nc.n\n")) == 2);
    CHECK(intOf(vm, *static_cast<const ModuleValue&>(vm.arena().deref(counter)).member(vm, "n")) == 2);
    CHECK_THROWS_MSG(vm.runSource("import(\"counter\").n = 5\n"), "cannot assign to 'n' of module 'counter' from outside it");
    // A frozen module runs as an imported module: argmain is False.
    vm.registerSourceModule("whoami", "var main = argmain\nvar n = len(arglist)\n");
    vm.setArgs({"x", "y"});
    CHECK(strOf(vm, vm.runSource("var w = import(\"whoami\")\n[w.main, w.n]\n")) == "[False, 0]");
    // Errors inside it are reported in the file <name>, at import time.
    vm.registerSourceModule("broken", "var a = 1\nvar b = a // 0\n");
    try {
        vm.runSource("import(\"broken\")\n", "app.ki");
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(e.file == "<broken>");
        CHECK(e.span.line == 2);
    }
    vm.registerSourceModule("badsyntax", "var = \n");
    try {
        vm.importModule("badsyntax");
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(e.file == "<badsyntax>");
    }
    // An uncaught throw at import is attributed too.
    vm.registerSourceModule("thrower", "throw \"at import\"\n");
    try {
        vm.importModule("thrower");
        CHECK(false);
    } catch (const KiritoThrow& t) {
        CHECK(t.file == "<thrower>");
    }
    // An empty module imports with no members.
    vm.registerSourceModule("empty", "");
    CHECK(static_cast<const ModuleValue&>(vm.arena().deref(vm.importModule("empty"))).memberList(vm).empty());
}

void libraryPaths() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("kirito_api_vm_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir / "second");
    { std::ofstream(dir / "helper.ki") << "var value = 1\nvar who = Function(): return \"first\"\n"; }
    { std::ofstream(dir / "second" / "helper.ki") << "var value = 2\n"; }
    { std::ofstream(dir / "second" / "only2.ki") << "var value = 3\n"; }
    {
        KiritoVM vm;
        const std::size_t before = vm.libPaths().size();
        vm.addLibPath(dir.string());
        vm.addLibPath((dir / "second").string());
        CHECK(vm.libPaths().size() == before + 2);
        CHECK(vm.libPaths()[before] == dir.string());
        // The earlier directory wins; a later one is searched when the earlier lacks the file.
        CHECK(intOf(vm, vm.runSource("import(\"helper\").value\n")) == 1);
        CHECK(intOf(vm, vm.runSource("import(\"only2\").value\n")) == 3);
        // The ".ki" suffix is accepted and reaches the same cached module.
        CHECK(vm.importModule("helper.ki") == vm.importModule("helper"));
        // A function of an imported file reports that file and module while it runs.
        std::string chunk, module;
        vm.registerGlobal("where", vm.alloc(std::make_unique<NativeFunction>(
            "where", [&chunk, &module](KiritoVM& v, std::span<const Handle>) -> Handle {
                chunk = v.currentChunkFile();
                module = v.currentModuleName();
                return v.none();
            })));
        { std::ofstream(dir / "probe.ki") << "var run = Function(): where()\n"; }
        vm.runSource("import(\"probe\").run()\n", "app.ki");
        CHECK(chunk == (dir / "probe.ki").string());
        CHECK(module == "probe");
        vm.runSource("where()\n", "app.ki");
        CHECK(chunk == "app.ki" && module.empty());
        CHECK(vm.currentChunkFile().empty() && vm.currentModuleName().empty());   // nothing running
    }
    fs::remove_all(dir);
}

// ---- registries -----------------------------------------------------------------------------------------
void classAndDeserializerRegistries() {
    KiritoVM vm;
    CHECK(vm.findClass("Nope") == nullptr);
    CHECK(vm.findClassFuzzy("Nope") == nullptr);
    RootScope rs(vm);
    Handle point = rs.add(vm.runSource("class Point:\n    var x = 0\nPoint\n"));
    const Handle* found = vm.findClass("Point");                   // a class statement registers itself
    CHECK(found && *found == point);
    // Fuzzy lookup: the same bare name under any module qualifier.
    Handle other = rs.add(vm.runSource("class Other:\n    var y = 1\nOther\n"));
    vm.registerClass("geo:Shape", other);
    CHECK(vm.findClass("Shape") == nullptr);
    const Handle* fuzzy = vm.findClassFuzzy("Shape");
    CHECK(fuzzy && *fuzzy == other);
    const Handle* exact = vm.findClassFuzzy("geo:Shape");
    CHECK(exact && *exact == other);
    const Handle* qualified = vm.findClassFuzzy("elsewhere:Point");   // an old qualified name finds a bare one
    CHECK(qualified && *qualified == point);
    // registerClass replaces.
    vm.registerClass("geo:Shape", point);
    CHECK(*vm.findClass("geo:Shape") == point);
    // stopIterationClass is the global StopIteration, by identity.
    CHECK(vm.stopIterationClass() == vm.runSource("StopIteration\n"));
    // Deserializers: absent, registered, replaced.
    CHECK(vm.findDeserializer("Thing") == nullptr);
    vm.registerDeserializer("Thing", [](KiritoVM& v, Handle) -> Handle { return v.makeInt(1); });
    const auto* d1 = vm.findDeserializer("Thing");
    CHECK(d1 && intOf(vm, (*d1)(vm, vm.none())) == 1);
    vm.registerDeserializer("Thing", [](KiritoVM& v, Handle) -> Handle { return v.makeInt(2); });
    const auto* d2 = vm.findDeserializer("Thing");
    CHECK(d2 && intOf(vm, (*d2)(vm, vm.none())) == 2);
    KiritoVM fresh;                                                 // registries are per VM
    CHECK(fresh.findDeserializer("Thing") == nullptr && fresh.findClass("geo:Shape") == nullptr);
}

// ---- GC control -----------------------------------------------------------------------------------------
void gcControlAndStatistics() {
    KiritoVM vm;
    CHECK(vm.gcEnabled());
    // A major collection frees what nothing roots, counts itself and its time.
    const std::size_t majors = vm.gcMajorCount();
    {
        GcPauseScope fill(vm);
        for (int i = 0; i < 2000; ++i) vm.makeString("junk" + std::to_string(i));
    }
    const std::size_t liveBefore = vm.liveCount();
    vm.collectGarbage();
    CHECK(vm.gcMajorCount() == majors + 1);
    CHECK(vm.liveCount() < liveBefore);
    CHECK(vm.gcMajorNanos() > 0);
    CHECK(vm.arenaCapacity() >= vm.liveCount());
    const std::size_t capacity = vm.arenaCapacity();
    vm.collectGarbage();
    CHECK(vm.arenaCapacity() == capacity);                          // never shrinks
    // A minor collection promotes the survivors: the nursery is empty afterwards.
    const std::size_t minors = vm.gcMinorCount();
    RootScope rs(vm);
    Handle kept = rs.add(vm.makeString("young"));
    CHECK(vm.youngCount() > 0);
    const uint64_t minorNs = vm.gcMinorNanos();
    vm.minorCollect();
    CHECK(vm.gcMinorCount() == minors + 1);
    CHECK(vm.youngCount() == 0);
    CHECK(vm.gcMinorNanos() >= minorNs);
    CHECK(strOf(vm, kept) == "young");
    // setGcEnabled(false): no automatic collection at all; an explicit one still runs.
    vm.setGcThreshold(1);
    vm.setGcEnabled(false);
    CHECK(!vm.gcEnabled());
    const std::size_t m0 = vm.gcMinorCount(), M0 = vm.gcMajorCount();
    for (int i = 0; i < 100; ++i) vm.makeFloat(i);
    CHECK(vm.gcMinorCount() == m0 && vm.gcMajorCount() == M0);
    vm.collectGarbage();
    CHECK(vm.gcMajorCount() == M0 + 1);
    vm.setGcEnabled(true);
    // setGcThreshold(1): a collection at every allocation, every 8th of them major.
    const std::size_t m1 = vm.gcMinorCount(), M1 = vm.gcMajorCount();
    for (int i = 0; i < 64; ++i) vm.makeFloat(i);
    CHECK((vm.gcMinorCount() - m1) + (vm.gcMajorCount() - M1) == 64);
    CHECK(vm.gcMajorCount() - M1 == 8);
    // setGcThreshold(n): one collection per n allocations.
    vm.setGcThreshold(10);
    const std::size_t m2 = vm.gcMinorCount() + vm.gcMajorCount();
    for (int i = 0; i < 100; ++i) vm.makeFloat(i);
    const std::size_t collections = vm.gcMinorCount() + vm.gcMajorCount() - m2;
    CHECK(collections >= 9 && collections <= 11);
    // 0, and any value whose major interval (8 times it) would not fit a size_t, are rejected; the threshold in
    // force stays. The largest accepted value is SIZE_MAX / 8.
    CHECK(KiritoVM::maxGcThreshold() == SIZE_MAX / 8);
    const std::string range = "setGcThreshold: the threshold must be from 1 to " + std::to_string(SIZE_MAX / 8) + ", got ";
    CHECK_THROWS_MSG(vm.setGcThreshold(0), (range + "0").c_str());
    CHECK_THROWS_MSG(vm.setGcThreshold(SIZE_MAX / 8 + 1), (range + std::to_string(SIZE_MAX / 8 + 1)).c_str());
    CHECK_THROWS_MSG(vm.setGcThreshold(SIZE_MAX), (range + std::to_string(SIZE_MAX)).c_str());
    CHECK_THROWS_MSG(KiritoVM::requireGcThreshold(0), (range + "0").c_str());
    const std::size_t m3 = vm.gcMinorCount() + vm.gcMajorCount();
    for (int i = 0; i < 100; ++i) vm.makeFloat(i);
    const std::size_t stillTen = vm.gcMinorCount() + vm.gcMajorCount() - m3;
    CHECK(stillTen >= 9 && stillTen <= 11);
    // The maximum itself: no collection in a short run (a wrapped interval would collect at once).
    vm.setGcThreshold(KiritoVM::maxGcThreshold());
    const std::size_t m4 = vm.gcMinorCount() + vm.gcMajorCount();
    for (int i = 0; i < 1000; ++i) vm.makeFloat(i);
    CHECK(vm.gcMinorCount() + vm.gcMajorCount() == m4);
    vm.setGcThreshold(10);
    // GcPauseScope pauses and restores the previous setting, also when nested and when unwinding.
    {
        GcPauseScope outer(vm);
        CHECK(!vm.gcEnabled());
        {
            GcPauseScope inner(vm);
            CHECK(!vm.gcEnabled());
        }
        CHECK(!vm.gcEnabled());
    }
    CHECK(vm.gcEnabled());
    try {
        GcPauseScope p(vm);
        throw KiritoError("unwind");
    } catch (const KiritoError&) {
    }
    CHECK(vm.gcEnabled());
    vm.setGcEnabled(false);
    { GcPauseScope p(vm); }
    CHECK(!vm.gcEnabled());                                          // restored to off, not forced on
    vm.setGcEnabled(true);
    // forEachLive visits exactly liveCount objects; hashSeed is fixed for the VM.
    std::size_t visited = 0;
    vm.arena().forEachLive([&visited](Object&) { ++visited; });
    CHECK(visited == vm.liveCount());
    CHECK(vm.arena().hashSeed() == vm.arena().hashSeed());
    CHECK(vm.arena().liveCount() == vm.liveCount() && vm.arena().youngCount() == vm.youngCount());
    CHECK(vm.arena().capacity() == vm.arenaCapacity());
}

// installStandardLibrary is the constructor's alone: a second call used to re-register every standard module over
// an embedder's registerModule override (a disabled `sys` came back), so it is private, and the override holds.
template <class V> concept CanReinstallStandardLibrary = requires(V& v) { v.installStandardLibrary(); };
static_assert(!CanReinstallStandardLibrary<KiritoVM>);
// installBuiltins likewise: a second call re-defined every builtin over an embedder's registerGlobal replacement.
template <class V> concept CanReinstallBuiltins = requires(V& v) { v.installBuiltins(); };
static_assert(!CanReinstallBuiltins<KiritoVM>);

// ---- call limits ----------------------------------------------------------------------------------------
void callLimits() {
    KiritoVM vm;
    CHECK(vm.callDepth() == 0);
    // The depth seen by a native called from Kirito code.
    std::size_t seen = 0;
    vm.registerGlobal("depth", vm.alloc(std::make_unique<NativeFunction>(
        "depth", [&seen](KiritoVM& v, std::span<const Handle>) -> Handle { seen = v.callDepth(); return v.none(); })));
    vm.runSource("var a = Function(): depth()\nvar b = Function(): a()\nb()\n");
    CHECK(seen >= 2);
    const std::size_t viaTwo = seen;
    vm.runSource("var a = Function(): depth()\na()\n");
    CHECK(seen == viaTwo - 1);
    CHECK(vm.callDepth() == 0);
    // setMaxCallDepth: recursion past the limit is the catchable error; the VM recovers.
    vm.setMaxCallDepth(50);
    CHECK_THROWS_MSG(vm.runSource("var r = Function(n): return r(n + 1)\nr(0)\n"), "maximum recursion depth exceeded");
    CHECK(vm.callDepth() == 0);
    CHECK(intOf(vm, vm.runSource("var r = Function(n):\n    if n == 0:\n        return 0\n    return 1 + r(n - 1)\nr(40)\n")) == 40);
    // enterCall / leaveCall directly: the call past the limit throws and does not count.
    vm.setMaxCallDepth(2);
    vm.enterCall();
    vm.enterCall();
    CHECK(vm.callDepth() == 2);
    CHECK_THROWS_MSG(vm.enterCall(), "maximum recursion depth exceeded");
    CHECK(vm.callDepth() == 2);
    vm.leaveCall();
    vm.leaveCall();
    CHECK(vm.callDepth() == 0);
    // CallGuard: RAII, restored on unwinding.
    {
        CallGuard g1(vm);
        CHECK(vm.callDepth() == 1);
        try {
            CallGuard g2(vm);
            CallGuard g3(vm);
            CHECK(false);
        } catch (const KiritoError& e) {
            CHECK(std::string(e.what()) == "maximum recursion depth exceeded");
        }
        CHECK(vm.callDepth() == 1);
    }
    CHECK(vm.callDepth() == 0);
    // A native that recurses by itself and uses CallGuard is bounded by the same limit.
    vm.setMaxCallDepth(100);
    struct Recurse {
        static int64_t go(KiritoVM& v, int64_t n) {
            CallGuard g(v);
            return n == 0 ? 0 : 1 + go(v, n - 1);
        }
    };
    CHECK(Recurse::go(vm, 90) == 90);
    CHECK_THROWS_MSG(Recurse::go(vm, 1000), "maximum recursion depth exceeded");
    CHECK(vm.callDepth() == 0);
    // setMaxStackBytes: a small byte budget stops recursion first, at any call-count limit.
    vm.setMaxCallDepth(1000000);
    vm.setMaxStackBytes(64 * 1024);
    CHECK_THROWS_MSG(vm.runSource("var r = Function(n): return r(n + 1)\nr(0)\n"), "maximum recursion depth exceeded");
    vm.setMaxStackBytes(6u * 1024 * 1024);
    vm.setMaxCallDepth(1000);
    CHECK(intOf(vm, vm.runSource("1\n")) == 1);
    // A limit of 0 would refuse every call: rejected, and the limit in force stays.
    CHECK_THROWS_MSG(vm.setMaxCallDepth(0), "setMaxCallDepth: the limit must be at least 1, got 0");
    CHECK_THROWS_MSG(vm.setMaxStackBytes(0), "setMaxStackBytes: the limit must be at least 1, got 0");
    CHECK(intOf(vm, vm.runSource("var r = Function(n):\n    if n == 0:\n        return 0\n    return 1 + r(n - 1)\nr(200)\n")) == 200);
    // The boundary: a limit of 1 allows exactly one call.
    vm.setMaxCallDepth(1);
    CHECK(intOf(vm, vm.runSource("var f = Function(): return 7\nf()\n")) == 7);
    CHECK_THROWS_MSG(vm.runSource("var r = Function(n): return n if n > 0 else r(n + 1)\nr(0)\n"),
                     "maximum recursion depth exceeded");   // recursive, so never inlined: two nested calls
    vm.setMaxCallDepth(1000);
}

// ---- diagnostics ----------------------------------------------------------------------------------------
void diagnostics() {
    KiritoVM vm;
    CHECK(vm.lastTraceback().empty());
    // lastTraceback: the chain of the last error that Kirito code caught.
    vm.runSource("var inner = Function(): return 1 // 0\nvar outer = Function(): return inner()\n"
                 "try:\n    outer()\ncatch String:\n    pass\n", "tb.ki");
    const auto& tb = vm.lastTraceback();
    CHECK(tb.size() >= 2);
    if (tb.size() >= 2) {
        CHECK(tb[0].function == "inner" && tb[0].line == 1 && tb[0].file == "tb.ki");
        CHECK(tb[1].function == "outer" && tb[1].line == 2);
    }
    // An error that escapes to C++ does not replace it.
    const std::size_t caughtSize = tb.size();
    CHECK_THROWS_MSG(vm.runSource("1 // 0\n"), "division by zero");
    CHECK(vm.lastTraceback().size() == caughtSize);
    // setLastTraceback replaces it; sys.traceback() shows it.
    vm.setLastTraceback({TraceFrame{"fn", "file.ki", 9}});
    CHECK(vm.lastTraceback().size() == 1 && vm.lastTraceback()[0].line == 9);
    CHECK(strOf(vm, vm.runSource("import(\"sys\").traceback()\n")).find("File \"file.ki\", line 9, in fn") != std::string::npos);
    vm.setLastTraceback({});
    CHECK(vm.lastTraceback().empty());
    // Inlining switch.
    CHECK(vm.inliningEnabled());
    vm.setInliningEnabled(false);
    CHECK(!vm.inliningEnabled());
    CHECK(intOf(vm, vm.runSource("var sq = InlineFunction(x): return x * x\nsq(9)\n")) == 81);
    // A bare VM has no dispatcher.
    CHECK(vm.dispatcher() == nullptr);
    CHECK(!std::string(kVersion).empty());
    CHECK(strOf(vm, vm.runSource("import(\"sys\").version\n")) == kVersion);
}

// ---- several VMs on one thread --------------------------------------------------------------------------
void severalVms() {
    CHECK(KiritoVM::activeVM() == nullptr);
    auto a = std::make_unique<KiritoVM>();
    CHECK(KiritoVM::activeVM() == a.get());
    auto b = std::make_unique<KiritoVM>();
    CHECK(KiritoVM::activeVM() == b.get());
    auto c = std::make_unique<KiritoVM>();
    CHECK(KiritoVM::activeVM() == c.get());
    // Destroy the middle one: the newest stays active; destroy the newest: the oldest left is active.
    b.reset();
    CHECK(KiritoVM::activeVM() == c.get());
    c.reset();
    CHECK(KiritoVM::activeVM() == a.get());
    a.reset();
    CHECK(KiritoVM::activeVM() == nullptr);
    // Two VMs interleaved under a collection at every allocation stay independent.
    KiritoVM x, y;
    x.setGcThreshold(1);
    y.setGcThreshold(1);
    List lx(x), ly(y);
    for (int i = 0; i < 200; ++i) {
        lx.push(Value(x, "x" + std::to_string(i)));
        ly.push(Value(y, 1000.5 + i));
    }
    x.runSource("var tmp = [1, 2, 3] * 10\n");
    y.collectGarbage();
    CHECK(lx.size() == 200 && ly.size() == 200);
    CHECK(lx[199].asStringRef() == "x199");
    CHECK(ly[0].asFloat() == 1000.5);
    // The same handle bits name different objects in different VMs: a handle is meaningful only in its VM.
    Handle hx = x.makeString("only in x");
    CHECK(x.stringify(hx) == "only in x");
    CHECK(!y.arena().holds(hx) || y.stringify(hx) != "only in x");
}

// ---- the dispatcher -------------------------------------------------------------------------------------
void dispatcherSettings() {
    CHECK(KiritoDispatcher::cpuCount() >= 1);
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("kirito_api_disp_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    { std::ofstream(dir / "dmod.ki") << "var v = 99\n"; }
    {
        KiritoDispatcher d;
        // Settings made before the main VM exists are applied when it is created.
        d.setMaxCallDepth(30);
        d.setInliningEnabled(false);
        d.setGcThreshold(1);
        KiritoVM& vm = d.mainVM();
        CHECK(&d.mainVM() == &vm);                                       // one main VM
        CHECK(vm.dispatcher() == &d);
        CHECK(!vm.inliningEnabled());
        CHECK_THROWS_MSG(vm.runSource("var r = Function(n): return r(n + 1)\nr(0)\n"), "maximum recursion depth exceeded");
        CHECK(intOf(vm, vm.runSource("var r = Function(n):\n    if n == 0:\n        return 0\n    return 1 + r(n - 1)\nr(20)\n")) == 20);
        const std::size_t c0 = vm.gcMinorCount() + vm.gcMajorCount();
        for (int i = 0; i < 16; ++i) vm.makeFloat(i);
        CHECK(vm.gcMinorCount() + vm.gcMajorCount() - c0 == 16);
        // Settings made after reach the existing main VM.
        d.setMaxCallDepth(1000);
        d.setInliningEnabled(true);
        CHECK(vm.inliningEnabled());
        CHECK(intOf(vm, vm.runSource("var r = Function(n):\n    if n == 0:\n        return 0\n    return 1 + r(n - 1)\nr(200)\n")) == 200);
        // setMaxCallDepth(0) is the dispatcher's "VM default": the existing main VM gets the default, not 0.
        d.setMaxCallDepth(30);
        CHECK_THROWS_MSG(vm.runSource("var r = Function(n): return r(n + 1)\nr(0)\n"), "maximum recursion depth exceeded");
        d.setMaxCallDepth(0);
        CHECK(intOf(vm, vm.runSource("var r = Function(n):\n    if n == 0:\n        return 0\n    return 1 + r(n - 1)\nr(200)\n")) == 200);
        // setGcThreshold(0) keeps the current cadence (it does not turn collection into every-allocation).
        d.setGcThreshold(0);
        // A threshold the VM cannot pin is rejected by the dispatcher too, before a worker could read it.
        CHECK_THROWS_MSG(d.setGcThreshold(SIZE_MAX), "setGcThreshold: the threshold must be from 1 to");
        const std::size_t c1 = vm.gcMinorCount() + vm.gcMajorCount();
        for (int i = 0; i < 16; ++i) vm.makeFloat(i);
        CHECK(vm.gcMinorCount() + vm.gcMajorCount() - c1 == 16);    // still the earlier threshold of 1
        d.addLibPath(dir.string());
        bool listed = false;
        for (const auto& p : vm.libPaths()) listed = listed || p == dir.string();
        CHECK(listed);
        CHECK(intOf(vm, vm.runSource("import(\"dmod\").v\n")) == 99);
        // The main VM has `parallel`.
        CHECK(vm.arena().deref(vm.importModule("parallel")).kind() == ValueKind::Module);
        // shutdown is idempotent, and the destructor after it is fine.
        d.shutdown();
        d.shutdown();
    }
    {   // addLibPath alone creates the main VM, and gives it the directory once.
        KiritoDispatcher d;
        d.addLibPath(dir.string());
        CHECK(intOf(d.mainVM(), d.mainVM().runSource("import(\"dmod\").v\n")) == 99);
        CHECK(d.mainVM().libPaths() == std::vector<std::string>{dir.string()});
        d.addLibPath("second");
        CHECK((d.mainVM().libPaths() == std::vector<std::string>{dir.string(), "second"}));
        // A worker VM configured afterwards gets each directory once too.
        KiritoVM worker;
        d.configureVM(worker);
        CHECK((worker.libPaths() == std::vector<std::string>{dir.string(), "second"}));
    }
    {   // A threshold rejected before the main VM exists leaves the main VM (and workers) adaptive.
        KiritoDispatcher d;
        CHECK_THROWS_MSG(d.setGcThreshold(KiritoVM::maxGcThreshold() + 1), "setGcThreshold: the threshold must be from 1 to");
        d.setGcThreshold(KiritoVM::maxGcThreshold());                 // the largest valid value is accepted
        KiritoVM& vm = d.mainVM();
        const std::size_t c = vm.gcMinorCount() + vm.gcMajorCount();
        for (int i = 0; i < 1000; ++i) vm.makeFloat(i);
        CHECK(vm.gcMinorCount() + vm.gcMajorCount() == c);
    }
    {   // configureVM gives a bare VM `parallel` and the dispatcher's settings.
        KiritoDispatcher d;
        d.setInliningEnabled(false);
        KiritoVM bare;
        CHECK(bare.dispatcher() == nullptr);
        d.configureVM(bare);
        CHECK(bare.dispatcher() == &d);
        CHECK(!bare.inliningEnabled());
        CHECK(bare.arena().deref(bare.importModule("parallel")).kind() == ValueKind::Module);
    }
    fs::remove_all(dir);
}


// The task half of section 17, driven from C++ as the parallel module drives it: findFunctionBySpan locates a function
// literal, packArgs makes the argument blob, spawnTask runs it on a worker VM, taskDone polls, joinTask returns the
// dump blob once, and a failing, missing or edited function is reported through hasError / errorText.
void dispatcherTasks() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("kirito_api_tasks_" + std::to_string(std::random_device{}()));
    fs::create_directories(dir);
    const std::string file = (dir / "jobs.ki").string();
    const std::string source = "var scale = 3\n"
                               "var mul = Function(x, by = 2): return x * by * scale\n"
                               "var fail = Function(): throw \"worker says no\"\n"
                               "var outer = Function():\n    var inner = Function(y): return y + 1\n    return inner\n";
    { std::ofstream(file) << source; }
    Lexer lexer(source);
    std::vector<Token> tokens = lexer.tokenize();
    // Without the source text a function literal records none (an inline one used to record "()").
    const ast::Program bare = Parser(tokens).parseProgram();
    int bareDepth = -1;
    const ast::FunctionExpr* bareMul = findFunctionBySpan(bare, 2, 11, bareDepth);
    CHECK(bareMul != nullptr && bareMul->source.empty());
    Parser parser(std::move(tokens), lexer.source());
    const ast::Program program = parser.parseProgram();
    int depth = -1;
    const ast::FunctionExpr* mul = findFunctionBySpan(program, 2, 11, depth);
    CHECK(mul != nullptr && depth == 0);
    const ast::FunctionExpr* inner = findFunctionBySpan(program, 5, 17, depth);
    CHECK(inner != nullptr && depth == 1);
    CHECK(findFunctionBySpan(program, 1, 1, depth) == nullptr && findFunctionBySpan(program, 99, 1, depth) == nullptr);
    if (!mul || !inner) return;
    CHECK(mul->source == "(Function(x, by = 2): return x * by * scale)");
    const uint32_t mulLine = mul->span.line, mulCol = mul->span.col;

    KiritoDispatcher d(std::uint64_t{7});
    KiritoVM& vm = d.mainVM();
    auto run = [&](uint32_t line, uint32_t col, std::vector<Handle> pos, std::vector<NamedArg> named,
                   std::string fnSource, bool& hasError, std::string& errorText) {
        const uint64_t id = d.spawnTask(file, line, col, packArgs(vm, pos, named), "", fnSource);
        const std::string blob = d.joinTask(id, hasError, errorText);
        CHECK(d.taskDone(id));                                   // joined: unknown now, so done
        CHECK_THROWS_MSG(d.joinTask(id, hasError, errorText), "parallel: invalid task handle");   // once only
        return blob;
    };
    bool hasError = true;
    std::string errorText;
    std::string blob = run(mulLine, mulCol, {vm.makeInt(5)}, {{"by", vm.makeInt(10)}}, mul->source, hasError, errorText);
    CHECK(!hasError && errorText.empty());
    CHECK(vm.stringify(dumpfmt::read(vm, blob)) == "150");
    blob = run(mulLine, mulCol, {vm.makeInt(4)}, {}, "", hasError, errorText);        // no source check, default `by`
    CHECK(!hasError && vm.stringify(dumpfmt::read(vm, blob)) == "24");
    // A worker failure: a Kirito throw, an argument error, an unknown position, and a source that no longer matches.
    run(3, 12, {}, {}, "", hasError, errorText);
    CHECK(hasError && errorText.find("worker says no") != std::string::npos);
    run(mulLine, mulCol, {}, {}, "", hasError, errorText);
    CHECK(hasError && errorText.find("missing required argument 'x'") != std::string::npos);
    run(1, 1, {}, {}, "", hasError, errorText);
    CHECK(hasError && errorText.find("could not locate the spawned function") != std::string::npos);
    run(mulLine, mulCol, {vm.makeInt(1)}, {}, "Function(x): return x", hasError, errorText);
    CHECK(hasError && errorText.find("has changed since the function was loaded") != std::string::npos);
    // A nested function sees none of its enclosing function's locals, but its own argument works.
    blob = run(inner->span.line, inner->span.col, {vm.makeInt(41)}, {}, "", hasError, errorText);
    CHECK(!hasError && vm.stringify(dumpfmt::read(vm, blob)) == "42");
    // A file that does not exist.
    const uint64_t missing = d.spawnTask((dir / "nope.ki").string(), 1, 1, packArgs(vm, {}, {}));
    d.joinTask(missing, hasError, errorText);
    CHECK(hasError && errorText.find("cannot read source file") != std::string::npos);
    CHECK(d.taskDone(123456789));                                // an id it never issued
    CHECK_THROWS_MSG(d.joinTask(123456789, hasError, errorText), "parallel: invalid task handle");
    // The other primitives are found by id, and only by their own kind's lookup.
    CHECK_THROWS_MSG(d.createBarrier(0), "parallel.Barrier: parties must be >= 1");
    auto barrier = d.createBarrier(1);
    CHECK(barrier->parties() == 1 && d.barrierById(barrier->id()) == barrier && d.queueById(barrier->id()) == nullptr);
    int64_t index = 99;
    CHECK(barrier->wait(std::nullopt, index) == WaitResult::Ok && index == 0);   // one party: never blocks
    auto sem = d.createSemaphore(1);
    CHECK(d.semaphoreById(sem->id()) == sem && d.lockById(sem->id()) == nullptr && d.eventById(sem->id()) == nullptr);
    // After shutdown no task starts.
    d.shutdown();
    CHECK_THROWS_MSG(d.spawnTask(file, mulLine, mulCol, packArgs(vm, std::vector<Handle>{vm.makeInt(1)}, {})),
                     "parallel: the dispatcher is shutting down");
    fs::remove_all(dir);
}

// registerGlobal and registerClass store the embedder's Handle: an empty or a collected one is refused at once
// (`<op>: the Handle is empty or stale`), and nothing is bound; a live one is stored.
void registriesRefuseAnEmptyOrStaleHandle() {
    KiritoVM vm;
    Handle stale = vm.makeString("collected");
    vm.collectGarbage();
    CHECK(!vm.arena().holds(stale));
    for (Handle bad : {Handle{}, stale}) {
        CHECK_THROWS_MSG(vm.registerGlobal("bad", bad), "registerGlobal: the Handle is empty or stale");
        CHECK_THROWS_MSG(vm.registerClass("Bad", bad), "registerClass: the Handle is empty or stale");
    }
    CHECK_THROWS_MSG(vm.runSource("bad\n"), "name 'bad' is not defined");
    CHECK(vm.findClass("Bad") == nullptr);
    vm.registerGlobal("good", vm.makeString("ok"));
    CHECK(strOf(vm, vm.runSource("good\n")) == "ok");
}

// The cross-VM primitives of section 17 driven straight from C++, each WaitResult the doc lists: Event set / clear /
// isset / wait, a Lock's Reentrant and its release by another thread, a Semaphore that grows past its start, a
// Barrier broken by a timeout and by resetBarrier, a queue that drains after close, and Aborted after shutdown.
// (Why C++: these are C++ classes; the parallel module's .ki goldens cover the Kirito face.)
void waitablePrimitivesFromCpp() {
    KiritoDispatcher d;
    const double brief = 0.01;
    auto event = d.createEvent();
    CHECK(!event->isset() && event->wait(brief) == WaitResult::TimedOut);
    event->set();
    CHECK(event->isset() && event->wait(brief) == WaitResult::Ok && event->wait(std::nullopt) == WaitResult::Ok);
    event->clear();
    CHECK(!event->isset() && event->wait(0.0) == WaitResult::TimedOut);
    CHECK(d.eventById(event->id()) == event);

    auto lock = d.createLock();
    CHECK(!lock->locked() && !lock->release());                                  // not held: release is false
    CHECK(lock->acquire(true, std::nullopt) == WaitResult::Ok && lock->locked());
    CHECK(lock->acquire(true, brief) == WaitResult::Reentrant);                 // the same thread again
    WaitResult other = WaitResult::Ok;
    std::thread contender([&] { other = lock->acquire(false, std::nullopt); });
    contender.join();
    CHECK(other == WaitResult::TimedOut);                                        // held elsewhere, block = false
    std::thread releaser([&] { other = lock->release() ? WaitResult::Ok : WaitResult::Broken; });
    releaser.join();
    CHECK(other == WaitResult::Ok && !lock->locked());                           // another thread may release it

    auto sem = d.createSemaphore(0);
    CHECK(sem->acquire(false, std::nullopt) == WaitResult::TimedOut && sem->acquire(true, brief) == WaitResult::TimedOut);
    CHECK(sem->release() && sem->release());                                     // past the start count
    CHECK(sem->acquire(false, std::nullopt) == WaitResult::Ok && sem->acquire(true, brief) == WaitResult::Ok);
    CHECK(sem->acquire(false, std::nullopt) == WaitResult::TimedOut);
    CHECK_THROWS_MSG(d.createSemaphore(-1), "parallel.Semaphore: value must be >= 0");

    auto barrier = d.createBarrier(2);
    int64_t index = -1;
    CHECK(barrier->parties() == 2 && barrier->nwaiting() == 0);
    CHECK(barrier->wait(brief, index) == WaitResult::Broken && index == 0);      // nobody came: the round breaks
    WaitResult waited = WaitResult::Ok;
    int64_t waitedIndex = -1;
    std::thread waiter([&] { waited = barrier->wait(std::nullopt, waitedIndex); });
    while (barrier->nwaiting() == 0) std::this_thread::yield();
    barrier->resetBarrier();                                                     // breaks the round it waits in
    waiter.join();
    CHECK(waited == WaitResult::Broken && waitedIndex == 0 && barrier->nwaiting() == 0);
    std::thread partner([&] { waited = barrier->wait(std::nullopt, waitedIndex); });
    CHECK(barrier->wait(std::nullopt, index) == WaitResult::Ok);                 // a full round after the reset
    partner.join();
    CHECK(waited == WaitResult::Ok && index + waitedIndex == 1);

    auto queue = d.createQueue(1);
    std::string out;
    CHECK(queue->empty() && !queue->full() && queue->get(false, std::nullopt, out) == WaitResult::TimedOut);
    CHECK(queue->put("a", true, std::nullopt) == WaitResult::Ok && queue->full() && queue->size() == 1);
    CHECK(queue->put("b", true, brief) == WaitResult::TimedOut && queue->put("b", false, std::nullopt) == WaitResult::TimedOut);
    queue->close();
    CHECK(queue->closed() && queue->put("c", true, std::nullopt) == WaitResult::Closed);
    CHECK(queue->get(true, std::nullopt, out) == WaitResult::Ok && out == "a");  // close() still drains
    CHECK(queue->get(true, std::nullopt, out) == WaitResult::Closed);

    d.shutdown();
    d.shutdown();                                                                // idempotent
    CHECK(event->wait(std::nullopt) == WaitResult::Aborted && lock->acquire(true, std::nullopt) == WaitResult::Aborted);
    CHECK(sem->acquire(true, std::nullopt) == WaitResult::Aborted && barrier->wait(std::nullopt, index) == WaitResult::Aborted);
    // setDispatcher is what configureVM calls; set by hand it is only a pointer the VM hands back.
    KiritoVM bare;
    bare.setDispatcher(&d);
    CHECK(bare.dispatcher() == &d);
    bare.setDispatcher(nullptr);
    CHECK(bare.dispatcher() == nullptr);
}

// KiritoError::span.col counts characters (code points), not UTF-8 bytes, for a compile error, a runtime error, an
// error inside an f-string field and the invalid-UTF-8 diagnostic; length stays the token's extent in bytes. (Why C++:
// the span is a C++ field; the .ki goldens error_columns_count_characters check the printed form.)
void errorColumnsCountCharacters() {
    KiritoVM vm;
    auto spanOf = [&](const std::string& source) {
        try { vm.runSource(source); } catch (const KiritoError& e) { return e.span; }
        return SourceSpan{};
    };
    SourceSpan compileError = spanOf("var s = \"\u00e9\u00e9\" + nope\n");             // two 2-byte characters
    CHECK(compileError.line == 1 && compileError.col == 16);
    SourceSpan runtimeError = spanOf("var s = \"\u65e5\U0001F600\" + 1 // 0\n");      // a 3- and a 4-byte character
    CHECK(runtimeError.line == 1 && runtimeError.col == 18);
    SourceSpan inField = spanOf("var s = f\"\u00fc{'\u00e4' + nope}\"\n");
    CHECK(inField.line == 1 && inField.col == 19);
    SourceSpan invalid = spanOf("var s = \"\u00e9\xff\"\n");                          // the bad byte is the 11th character
    CHECK(invalid.line == 1 && invalid.col == 11);
    auto toks = Lexer("\"\u00e9\u00e9\" + x\n").tokenize();
    CHECK(toks[0].span.col == 1 && toks[0].span.length == 6 && toks[1].span.col == 6 && toks[2].span.col == 8);
}

}  // namespace

int main() {
    runSourceContract();
    nativeExceptionsPassThrough();
    runReplContract();
    evalInContract();
    evalInRejectsANonScopeHandle();
    evalInSeesTheWholeParentChain();
    stringifyContract();
    scalarConstruction();
    scopesAndArguments();
    registerGlobalContract();
    moduleRegistration();
    sourceModules();
    libraryPaths();
    classAndDeserializerRegistries();
    gcControlAndStatistics();
    callLimits();
    diagnostics();
    severalVms();
    dispatcherSettings();
    dispatcherTasks();
    waitablePrimitivesFromCpp();
    registriesRefuseAnEmptyOrStaleHandle();
    errorColumnsCountCharacters();
    return RUN_TESTS();
}
