// Static-analysis warnings: unused variables, ignored non-None results, and the `discard` keyword.
// C++ because it inspects Warning objects; a .ki program cannot see the analyzer's output.
#include <algorithm>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// Analyze a source string and return the warning messages (without file:line:col prefixes).
static std::vector<std::string> warn(const std::string& src) {
    Parser parser(Lexer(src).tokenize());
    ast::Program program = parser.parseProgram();
    static KiritoVM vm;   // only its builtin signatures are read
    Analyzer analyzer(builtinCallCheck(vm));
    std::vector<std::string> msgs;
    for (const auto& w : analyzer.analyze(program)) msgs.push_back(w.message);
    return msgs;
}
static bool has(const std::vector<std::string>& v, const std::string& needle) {
    for (const auto& s : v) if (s.find(needle) != std::string::npos) return true;
    return false;
}

int main() {
    // --- unused local variable (inside a function) ---
    {
        auto w = warn("var f = Function():\n    var unused = 5\n    return 1\n");
        CHECK(has(w, "variable 'unused' is assigned but never used"));
    }
    // a used local does not warn
    {
        auto w = warn("var f = Function():\n    var x = 5\n    return x\n");
        CHECK(!has(w, "never used"));
    }
    // module-level names are exports, never flagged
    {
        auto w = warn("var exported = 5\n");
        CHECK(!has(w, "never used"));
    }
    // class members are never flagged
    {
        auto w = warn("class C:\n    var method = Function(self):\n        return 1\n");
        CHECK(!has(w, "never used"));
    }
    // parameters are never flagged as unused
    {
        auto w = warn("var f = Function(a, b):\n    return a\n");
        CHECK(!has(w, "never used"));
    }
    // private _names are never flagged
    {
        auto w = warn("var f = Function():\n    var _scratch = 5\n    return 1\n");
        CHECK(!has(w, "never used"));
    }

    // --- ignored non-None result ---
    {
        auto w = warn("var x = 1\nx + 2\n");  // bare arithmetic
        CHECK(has(w, "result of expression is unused"));
    }
    {
        auto w = warn("var a = [1, 2, 3]\na[0]\n");  // bare index
        CHECK(has(w, "result of expression is unused"));
    }
    {
        auto w = warn("var compute = Function() -> Integer:\n    return 5\ncompute()\n");
        CHECK(has(w, "result of expression is unused"));
    }
    // a None-returning function call is NOT flagged
    {
        auto w = warn("var act = Function() -> None:\n    return None\nact()\n");
        CHECK(!has(w, "result of expression is unused"));
    }
    // an unannotated function whose last statement is a bare return is treated as None-returning
    {
        auto w = warn("var act = Function():\n    var x = 1\n    return\nact()\n");
        CHECK(!has(w, "result of expression is unused"));
    }
    // calls to unknown/native functions are left alone (we can't know their return type)
    {
        auto w = warn("var io = import(\"io\")\nio.print(\"hi\")\n");
        CHECK(!has(w, "result of expression is unused"));
    }

    // --- discard suppresses the unused-result warning ---
    {
        auto w = warn("var compute = Function() -> Integer:\n    return 5\ndiscard compute()\n");
        CHECK(!has(w, "result of expression is unused"));
    }
    {
        auto w = warn("var x = 1\ndiscard x + 2\n");
        CHECK(!has(w, "result of expression is unused"));
    }

    // --- re-declaration within a block ---
    {
        auto w = warn("var f = Function():\n    var x = 1\n    var x = 2\n    return x\n");
        CHECK(has(w, "variable 'x' is re-declared in this block"));
    }
    // re-declaring in sibling branches is fine (different blocks)
    {
        auto w = warn("var f = Function(c):\n    if c:\n        var x = 1\n    else:\n        var x = 2\n    return 0\n");
        CHECK(!has(w, "re-declared"));
    }

    // --- a `var` in a NESTED block shadowing an outer binding of the SAME scope ---
    // The footgun: because if/while/for blocks SHARE the enclosing scope (function scoping), a
    // `var x` in a nested block silently REBINDS the enclosing `var x` instead of making a new local.
    {
        auto w = warn("var f = Function(number):\n    var x = number\n    if True:\n        var x = 12\n    return x\n");
        CHECK(has(w, "variable 'x' shadows an outer 'x'"));
    }
    // deeper nesting is still flagged
    {
        auto w = warn("var f = Function():\n    var x = 1\n    if True:\n        if True:\n            var x = 3\n    return x\n");
        CHECK(has(w, "shadows an outer 'x'"));
    }
    // a `var` reusing a PARAMETER name is the same silent rebind
    {
        auto w = warn("var f = Function(x):\n    var x = 5\n    return x\n");
        CHECK(has(w, "shadows an outer 'x'"));
    }
    // module-level too: a nested block's `var` rebinds the module binding
    {
        auto w = warn("var x = 1\nif True:\n    var x = 2\n");
        CHECK(has(w, "shadows an outer 'x'"));
    }
    // sibling if/else branches are NOT ancestors of each other -> NOT a shadow (legitimate)
    {
        auto w = warn("var f = Function(c):\n    if c:\n        var x = 1\n    else:\n        var x = 2\n    return 0\n");
        CHECK(!has(w, "shadows"));
    }
    // shadowing a name from an ENCLOSING function/module is a distinct, legitimate scope -> silent
    {
        auto w = warn("var x = 1\nvar f = Function():\n    var x = 2\n    return x\n");
        CHECK(!has(w, "shadows"));
    }
    // a same-block re-declaration is the OTHER rule (not "shadows") — the inner is not an ancestor
    {
        auto w = warn("var f = Function():\n    var x = 1\n    var x = 2\n    return x\n");
        CHECK(has(w, "re-declared in this block"));
        CHECK(!has(w, "shadows"));
    }
    // a `for` loop variable lives in the shared scope; a `var` of that name in the body rebinds it
    {
        auto w = warn("var f = Function():\n    for i in [1, 2]:\n        var i = 9\n    return 0\n");
        CHECK(has(w, "variable 'i' shadows an outer 'i'"));
    }
    // ...even from a block nested inside the loop body
    {
        auto w = warn("for i in [1]:\n    if True:\n        var i = 3\n");
        CHECK(has(w, "shadows an outer 'i'"));
    }
    // a `catch ... as e` binding likewise; a `var e` in the handler silently rebinds it
    {
        auto w = warn("try:\n    var q = 1\ncatch as e:\n    var e = 2\n");
        CHECK(has(w, "variable 'e' shadows an outer 'e'"));
    }
    // a `with ... as w` binding likewise
    {
        auto w = warn("var cm = 0\nwith cm as w:\n    var w = 5\n");
        CHECK(has(w, "variable 'w' shadows an outer 'w'"));
    }
    // sibling loops reusing a name are independent (each synthetic block is popped) -> silent
    {
        auto w = warn("for i in [1]:\n    var a = i\nfor i in [2]:\n    var b = i\n");
        CHECK(!has(w, "shadows"));
    }
    // a `var` after the loop, in the SAME block, is ordinary sequential reuse, not a nested rebind
    {
        auto w = warn("for i in [1]:\n    var z = i\nvar i = 5\n");
        CHECK(!has(w, "shadows"));
    }
    // a loop variable shadowing an ENCLOSING function/module name is legitimate lexical shadowing
    {
        auto w = warn("var i = 0\nvar f = Function():\n    for i in [1]:\n        var y = i\n    return 0\n");
        CHECK(!has(w, "shadows"));
    }

    // --- unreachable code after a terminator ---
    {
        auto w = warn("var f = Function():\n    return 1\n    var x = 2\n");
        CHECK(has(w, "unreachable code"));
    }
    {
        auto w = warn("var f = Function():\n    for i in [1, 2]:\n        break\n        var x = 9\n    return 0\n");
        CHECK(has(w, "unreachable code"));
    }
    // a final return is not "unreachable"
    {
        auto w = warn("var f = Function():\n    var x = 1\n    return x\n");
        CHECK(!has(w, "unreachable code"));
    }

    // --- self-assignment ---
    {
        auto w = warn("var x = 1\nx = x\n");
        CHECK(has(w, "self-assignment of 'x' has no effect"));
    }
    {
        auto w = warn("var a = 1\nvar b = 2\na = b\n");
        CHECK(!has(w, "self-assignment"));
    }

    // --- duplicate parameter name is a hard PARSE error now (not a warn-and-run) ---
    {
        bool threw = false;
        try {
            Parser(Lexer("var f = Function(a, b, a):\n    return a\n").tokenize()).parseProgram();
        } catch (const KiritoError& e) {
            threw = true;
            CHECK(std::string(e.what()).find("duplicate parameter name 'a'") != std::string::npos);
        }
        CHECK(threw);
    }
    {
        auto w = warn("var f = Function(a, b):\n    return a + b\n");
        CHECK(!has(w, "duplicate parameter"));   // distinct params: parses fine, no warning
    }

    // --- discard still runs the expression (side effects preserved) ---
    {
        KiritoVM vm;
        CHECK(vm.stringify(vm.runSource(
            "var io = import(\"io\")\nvar log = []\nvar f = Function():\n    log.append(1)\n    return 9\n"
            "discard f()\nlen(log)")) == "1");
    }

    // --- todo: warns with an optional reminder message ---
    {
        auto w = warn("todo \"wire up the cache\"\n");
        CHECK(has(w, "todo: wire up the cache"));
    }
    // bare todo warns with a default reminder
    {
        auto w = warn("todo\n");
        CHECK(has(w, "todo: not yet implemented"));
    }
    // todo inside a function body still warns
    {
        auto w = warn("var f = Function():\n    todo \"finish me\"\n    return 0\n");
        CHECK(has(w, "todo: finish me"));
    }
    // pass never warns (a plain no-op)
    {
        auto w = warn("pass\nvar f = Function():\n    pass\n    return 1\n");
        CHECK(!has(w, "todo"));
    }
    // the warning carries the todo's line:col location
    {
        Parser parser(Lexer("var x = 1\nif x == 1:\n    todo \"here\"\n").tokenize());
        ast::Program program = parser.parseProgram();
        static KiritoVM vm;   // only its builtin signatures are read
    Analyzer analyzer(builtinCallCheck(vm));
        auto formatted = formatWarnings(analyzer.analyze(program), "f.ki");
        bool found = false;
        for (const auto& s : formatted)
            if (s == "f.ki:3:5: warning: todo: here") found = true;
        CHECK(found);
    }
    // todo / pass are runtime no-ops (the program runs and produces a value)
    {
        KiritoVM vm;
        Handle r = vm.runSource("var f = Function():\n    pass\n    todo \"later\"\n    return 7\n    pass\nf()\n");
        CHECK(vm.stringify(r) == "7");
    }

    // v1.16.1 F02-1: a local READ before its declaration in source order — captured by an EARLIER-defined
    // nested function — must NOT be spuriously flagged "assigned but never used" (the analyzer once
    // dropped the markUsed because the local wasn't declared yet). The resolver resolves it fine.
    {
        auto w = warn("var outer = Function():\n"
                      "    var g = Function(): return y\n"   // g captures y, defined AFTER g
                      "    var y = 5\n"
                      "    return g()\n");
        CHECK(!has(w, "never used"));   // neither y nor g
    }
    // mutual recursion between two nested functions (CLAUDE.md says this must resolve) — no false warning
    {
        auto w = warn("var run = Function():\n"
                      "    var isEven = Function(n): return True if n == 0 else isOdd(n - 1)\n"
                      "    var isOdd = Function(n): return False if n == 0 else isEven(n - 1)\n"
                      "    return isEven(10)\n");
        CHECK(!has(w, "never used"));   // isOdd is referenced by isEven, defined before it
    }
    // ...but a genuinely-unused local ALONGSIDE a forward-captured one is STILL flagged (no false negative)
    {
        auto w = warn("var outer = Function():\n"
                      "    var g = Function(): return y\n"
                      "    var y = 5\n"
                      "    var dead = 99\n"
                      "    return g()\n");
        CHECK(has(w, "variable 'dead' is assigned but never used"));
        CHECK(!has(w, "'y' is assigned"));
    }

    // --- duplicate keyword argument at a call site ---
    {
        auto w = warn("var f = Function(a, b): return a + b\ndiscard f(a = 1, a = 2)\n");
        CHECK(has(w, "duplicate keyword argument 'a'"));
    }
    {   // distinct keywords do NOT warn (false-positive guard)
        auto w = warn("var f = Function(a, b): return a + b\ndiscard f(a = 1, b = 2)\n");
        CHECK(!has(w, "duplicate keyword argument"));
    }

    // --- self-referential initializer `var x = x` ---
    {
        auto w = warn("var f = Function():\n    var x = x\n    return 1\n");
        CHECK(has(w, "'x' is used in its own initializer"));
    }
    {   // a normal initializer does NOT warn (false-positive guard)
        auto w = warn("var a = 5\nvar b = a\ndiscard b\n");
        CHECK(!has(w, "used in its own initializer"));
    }

    // --- duplicate constant key in a dict literal ---
    {
        auto w = warn("var d = {\"a\": 1, \"a\": 2}\ndiscard d\n");
        CHECK(has(w, "duplicate key in dict literal"));
    }
    {
        auto w = warn("var d = {1: 1, 1: 2}\ndiscard d\n");
        CHECK(has(w, "duplicate key in dict literal"));
    }
    {   // distinct constant keys do NOT warn; nor do non-constant (expression) keys
        auto w = warn("var d = {\"a\": 1, \"b\": 2}\ndiscard d\n");
        CHECK(!has(w, "duplicate key"));
        auto w2 = warn("var k = \"a\"\nvar d = {k: 1, \"a\": 2}\ndiscard d\n");
        CHECK(!has(w2, "duplicate key"));   // one key is a name, not a constant -> not flagged
    }
    // --- REGRESSION (dup-dict-key float FALSE POSITIVE): distinct float literals that agree to 6
    //     printed digits must NOT collide. std::to_string(double) prints %f (6 fractional digits), so
    //     the old key conflated them and warned on legitimate code. Now keyed on exact bits.
    {
        auto w = warn("var d = {1.0000001: 1, 1.0000002: 2}\ndiscard d\n");
        CHECK(!has(w, "duplicate key"));
        auto w2 = warn("var d = {3.141592: 1, 3.141593: 2, 3.1415926: 3}\ndiscard d\n");
        CHECK(!has(w2, "duplicate key"));
        auto w3 = warn("var d = {2.5: 1, 2.5: 2}\ndiscard d\n");   // truly-equal floats still warn
        CHECK(has(w3, "duplicate key in dict literal"));
    }
    // --- REGRESSION (self-init on RE-DECLARATION false positive): `var x = 5; var x = x` reads the
    //     prior binding (valid), so it must NOT be flagged "used in its own initializer" (it still gets
    //     the separate re-declared warning). The genuine first-binding case is still flagged.
    {
        auto w = warn("var x = 5\nvar x = x\ndiscard x\n");
        CHECK(!has(w, "used in its own initializer"));
        auto w2 = warn("var y = y\ndiscard y\n");   // genuine first-binding self-init still warns
        CHECK(has(w2, "'y' is used in its own initializer"));
    }

    // --- read before declaration: the read must fail at run time, so every "may be fine" shape is silent ---
    {
        const std::string early = "is read before it is declared";
        CHECK(has(warn("discard zz\nvar zz = 1\n"), "variable 'zz' " + early));
        // the local hides the outer name for the whole body
        CHECK(has(warn("var zz = 7\nvar f = Function():\n    var n = zz\n    var zz = 5\n    return n + zz\n"), early));
        // ... and hides a builtin too
        CHECK(has(warn("discard len([1])\nvar len = 5\n"), "variable 'len' " + early));
        // a later loop pass may follow the declaration; so may a nested function's call
        CHECK(!has(warn("for i in range(3):\n    if i > 0:\n        discard p\n    var p = i\n"), early));
        CHECK(!has(warn("while True:\n    for i in range(3):\n        discard p\n    var p = 1\n"), early));
        CHECK(!has(warn("var f = Function():\n    return later\nvar later = 1\ndiscard f()\n"), early));
        // declared before the loop's read by the loop itself, a catch, or a with
        CHECK(!has(warn("for i in range(3):\n    discard i\n"), early));
        CHECK(!has(warn("try:\n    pass\ncatch as e:\n    discard e\n"), early));
        CHECK(!has(warn("if True:\n    var q = 1\nelse:\n    var q = 2\ndiscard q\n"), early));
        // a default is evaluated outside the body, so the body's names do not hide the outer one
        CHECK(!has(warn("var n = 1\nvar f = Function(a = n):\n    var n = a\n    return n\n"), early));
        // a declaration after the loop does not make a read inside the loop valid
        CHECK(has(warn("while True:\n    discard zz\nvar zz = 1\n"), early));
        // reported once per name, and `var x = x` keeps its own message only
        auto twice = warn("discard zz\ndiscard zz\nvar zz = 1\n");
        CHECK(std::count_if(twice.begin(), twice.end(), [&](const auto& m) { return m.find(early) != m.npos; }) == 1);
        CHECK(!has(warn("var y = y\ndiscard y\n"), early));
    }

    // --- calls to builtins that cannot bind ---
    {
        const std::string fails = "this call always fails: ";
        CHECK(has(warn("discard len(1, 2)\n"), fails + "len() takes at most 1 positional argument(s) but 2 given"));
        CHECK(has(warn("discard abs()\n"), fails + "abs() missing required argument 'x'"));
        CHECK(has(warn("discard round(1.5, nd = 2)\n"), fails + "round() got an unexpected keyword argument 'nd'"));
        CHECK(!has(warn("discard len([1])\ndiscard abs(x = -1)\ndiscard round(1.25, 1)\n"), fails));
        CHECK(!has(warn("discard max(1, 2, 3)\n"), fails));
        // the user's own function of that name, wherever it is declared
        CHECK(!has(warn("var len = Function(a, b):\n    return a + b\ndiscard len(1, 2)\n"), fails));
        CHECK(!has(warn("var f = Function():\n    return len(1, 2)\nvar len = Function(a, b):\n    return a\n"), fails));
        CHECK(!has(warn("var f = Function(len):\n    return len(1, 2)\n"), fails));
    }

    // --- a return annotation that excludes None, on a body that can plainly run off its end ---
    {
        const std::string open = "can end without returning one";
        auto body = [](const std::string& annotation, const std::string& text) {
            return warn("var f = Function(x) -> " + annotation + ":\n" + text);
        };
        CHECK(has(body("Integer", "    if x:\n        return 1\n"), open));
        CHECK(has(body("Integer", "    var y = x\n"), open));
        CHECK(has(body("Integer", "    if x:\n        return 1\n    else:\n        var y = 2\n"), open));
        CHECK(has(body("Integer", "    try:\n        return x\n    catch as e:\n        var y = e\n"), open));
        CHECK(!has(body("None", "    var y = x\n"), open));
        CHECK(!has(body("[Integer, None]", "    if x:\n        return 1\n"), open));
        CHECK(!has(body("Integer", "    if x:\n        return 1\n    else:\n        throw \"no\"\n"), open));
        // silent when only the author can know: chains, loops, a last call that may not return, placeholders
        CHECK(!has(body("Integer", "    if x > 0:\n        return 1\n    elif x <= 0:\n        return 2\n"), open));
        CHECK(!has(body("Integer", "    while True:\n        return 1\n"), open));
        CHECK(!has(body("Integer", "    for i in x:\n        return i\n"), open));
        CHECK(!has(body("Integer", "    x(1)\n"), open));
        CHECK(!has(body("Integer", "    pass\n"), open));
        CHECK(!has(body("Integer", "    todo\n"), open));
        // the finally always leaves the function
        CHECK(!has(body("Integer", "    try:\n        var y = x\n    finally:\n        return 1\n"), open));
    }

    // --- dividing a literal by a literal zero ---
    {
        const std::string fails = "this division always fails";
        for (const char* e : {"1 / 0", "1 // 0", "1 % 0", "1.5 / 0.0", "-3 // 0", "1 / -0.0"})
            CHECK(has(warn(std::string("discard ") + e + "\n"), fails));
        for (const char* e : {"0 / 1", "1 * 0", "x / 0", "\"%d\" % 0", "1 / 0.1"})
            CHECK(!has(warn(std::string("var x = 1\ndiscard ") + e + "\n"), fails));
    }

    return RUN_TESTS();
}
