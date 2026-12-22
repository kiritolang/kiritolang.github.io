// embed_dsl.cpp — a mini expression DSL. C++ owns the tokenizer, Pratt parser, and evaluator for
// a small language of Integers and identifiers with `+ - * /`, parentheses, and function calls.
// The FUNCTION table is populated from Kirito — every "function" the expression can call is a
// Kirito Function(args: List) returning any type. The evaluator therefore delegates every real computation
// to Kirito once it has assembled the argument list, which is the sort of embed pattern you'd
// use for a formula-language / spreadsheet cell.
//
// Flow: C++ (tokenise) -> C++ (Pratt-parse to AST) -> C++ (walk AST) -> Kirito (function body) ->
// C++ (aggregate) -> Kirito (next function) -> C++ (final value).

#include <array>
#include <cctype>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

struct Tok { enum K { Num, Ident, Plus, Minus, Star, Slash, LParen, RParen, Comma, End } k; std::string s; int64_t n = 0; };

class DslLexer {
public:
    explicit DslLexer(const std::string& s) : s_(s) {}
    Tok next() {
        while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_;
        if (i_ >= s_.size()) return {Tok::End, ""};
        char c = s_[i_];
        if (std::isdigit(static_cast<unsigned char>(c))) {
            std::size_t j = i_;
            while (j < s_.size() && std::isdigit(static_cast<unsigned char>(s_[j]))) ++j;
            Tok t{Tok::Num, s_.substr(i_, j - i_), std::stoll(s_.substr(i_, j - i_))};
            i_ = j;
            return t;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            std::size_t j = i_;
            while (j < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[j])) || s_[j] == '_')) ++j;
            Tok t{Tok::Ident, s_.substr(i_, j - i_)};
            i_ = j;
            return t;
        }
        ++i_;
        switch (c) {
            case '+': return {Tok::Plus,   "+"};
            case '-': return {Tok::Minus,  "-"};
            case '*': return {Tok::Star,   "*"};
            case '/': return {Tok::Slash,  "/"};
            case '(': return {Tok::LParen, "("};
            case ')': return {Tok::RParen, ")"};
            case ',': return {Tok::Comma,  ","};
            default:  throw std::runtime_error(std::string("dsl: unexpected char '") + c + "'");
        }
    }
private:
    std::string s_;
    std::size_t i_ = 0;
};

// Simple AST as a tagged union.
struct Ast {
    enum K { N, Bin, Call } k;
    int64_t n = 0;
    char op = 0;
    std::string fn;
    std::unique_ptr<Ast> lhs, rhs;
    std::vector<std::unique_ptr<Ast>> args;
};

class DslParser {
public:
    explicit DslParser(DslLexer& l) : l_(l) { cur_ = l_.next(); }
    std::unique_ptr<Ast> parseExpr() {
        auto e = parseSum();
        if (cur_.k != Tok::End) throw std::runtime_error("dsl: trailing input");
        return e;
    }
private:
    void eat() { cur_ = l_.next(); }
    std::unique_ptr<Ast> parseSum() {
        auto lhs = parseProd();
        while (cur_.k == Tok::Plus || cur_.k == Tok::Minus) {
            char op = cur_.k == Tok::Plus ? '+' : '-';
            eat();
            auto rhs = parseProd();
            auto n = std::make_unique<Ast>();
            n->k = Ast::Bin; n->op = op; n->lhs = std::move(lhs); n->rhs = std::move(rhs);
            lhs = std::move(n);
        }
        return lhs;
    }
    std::unique_ptr<Ast> parseProd() {
        auto lhs = parseAtom();
        while (cur_.k == Tok::Star || cur_.k == Tok::Slash) {
            char op = cur_.k == Tok::Star ? '*' : '/';
            eat();
            auto rhs = parseAtom();
            auto n = std::make_unique<Ast>();
            n->k = Ast::Bin; n->op = op; n->lhs = std::move(lhs); n->rhs = std::move(rhs);
            lhs = std::move(n);
        }
        return lhs;
    }
    std::unique_ptr<Ast> parseAtom() {
        if (cur_.k == Tok::Num) { auto n = std::make_unique<Ast>(); n->k = Ast::N; n->n = cur_.n; eat(); return n; }
        if (cur_.k == Tok::Ident) {
            std::string name = cur_.s;
            eat();
            if (cur_.k == Tok::LParen) {
                eat();
                auto n = std::make_unique<Ast>();
                n->k = Ast::Call; n->fn = name;
                if (cur_.k != Tok::RParen) {
                    while (true) {
                        n->args.push_back(parseSum());
                        if (cur_.k == Tok::Comma) { eat(); continue; }
                        break;
                    }
                }
                if (cur_.k != Tok::RParen) throw std::runtime_error("dsl: expected ')' in call");
                eat();
                return n;
            }
            // Bare identifier is a zero-arg function call.
            auto n = std::make_unique<Ast>();
            n->k = Ast::Call; n->fn = name;
            return n;
        }
        if (cur_.k == Tok::LParen) {
            eat();
            auto e = parseSum();
            if (cur_.k != Tok::RParen) throw std::runtime_error("dsl: expected ')'");
            eat();
            return e;
        }
        if (cur_.k == Tok::Minus) {
            eat();
            auto rhs = parseAtom();
            auto zero = std::make_unique<Ast>(); zero->k = Ast::N; zero->n = 0;
            auto n = std::make_unique<Ast>(); n->k = Ast::Bin; n->op = '-'; n->lhs = std::move(zero); n->rhs = std::move(rhs);
            return n;
        }
        throw std::runtime_error("dsl: expected expression");
    }
    DslLexer& l_;
    Tok cur_;
};

// The function table outlives every evaluation, so it PINS each Kirito Function (a bare Handle in a
// map is not a GC root). eval() returns a Value, which roots the result: a Handle returned raw would
// be unrooted while the caller evaluates the next operand.
class Env {
public:
    explicit Env(KiritoVM& vm) : vm_(vm) {}
    void define(const std::string& name, Handle fn) { fns_.insert_or_assign(name, PinnedHandle(vm_, fn)); }
    // Evaluate to a Value (whichever Kirito value the last function returned, or an Integer for
    // constants). Delegates arithmetic operators to Kirito too — so `+` on user-defined types
    // would just work (if we ever added them).
    Value eval(const Ast* a) {
        switch (a->k) {
            case Ast::N: return Value(vm_, a->n);
            case Ast::Bin: {
                Value l = eval(a->lhs.get());
                Value r = eval(a->rhs.get());
                std::string name = std::string("__op") + a->op;
                auto it = fns_.find(name);
                if (it == fns_.end()) throw std::runtime_error(std::string("dsl: no operator ") + a->op);
                List L(vm_); L.push(l); L.push(r);
                return callFn(it->second, L);
            }
            case Ast::Call: {
                auto it = fns_.find(a->fn);
                if (it == fns_.end()) throw std::runtime_error("dsl: unknown '" + a->fn + "'");
                List L(vm_);
                for (const auto& c : a->args) L.push(eval(c.get()));
                return callFn(it->second, L);
            }
        }
        throw std::runtime_error("dsl: unreachable");
    }
private:
    // A raw call returns a fresh, unrooted handle: adopt (pin) it before anything allocates.
    Value callFn(Handle fn, const List& args) {
        std::array<Handle, 1> raw{args.handle()};
        return Value::adopting(vm_, vm_.arena().deref(fn).call(vm_, raw));
    }

    KiritoVM& vm_;
    std::unordered_map<std::string, PinnedHandle> fns_;
};

// The payload of the Kirito `throw <value>` that f() raises. A Kirito throw reaches C++ as a
// KiritoThrow whose what() is a fixed label, so the thrown value is read from t.value (pinned
// first, as the docs require before anything allocates).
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

int main() {
    KiritoVM vm;
    vm.setGcThreshold(1);   // collect at every allocation: a Handle this program forgot to root fails here
    Env env(vm);
    // runSource hands back a fresh, unrooted handle; adopt it so it survives until define() pins it.
    auto compile = [&](const char* s) { return Value::adopting(vm, vm.runSource(s)); };

    // Operators — all four fold a 2-element list.
    env.define("__op+", compile("Function(a): return a[0] + a[1]\n"));
    env.define("__op-", compile("Function(a): return a[0] - a[1]\n"));
    env.define("__op*", compile("Function(a): return a[0] * a[1]\n"));
    env.define("__op/", compile("Function(a): return a[0] // a[1]\n"));    // floor div for the test

    // Some named functions.
    env.define("pi",  compile("Function(_): return 314\n"));                            // "pi × 100"
    env.define("min", compile(R"KI(
Function(a):
    var m = a[0]
    for x in a:
        if x < m:
            m = x
    return m
)KI"));
    env.define("max", compile(R"KI(
Function(a):
    var m = a[0]
    for x in a:
        if x > m:
            m = x
    return m
)KI"));
    env.define("clamp", compile(R"KI(
Function(a):
    var x = a[0]
    var lo = a[1]
    var hi = a[2]
    if x < lo:
        return lo
    if x > hi:
        return hi
    return x
)KI"));

    auto eval = [&](const char* src) {
        DslLexer l(src);
        DslParser p(l);
        auto ast = p.parseExpr();
        return env.eval(ast.get());
    };

    CHECK(eval("1 + 2 * 3").asInt("") == 7);
    CHECK(eval("(1 + 2) * 3").asInt("") == 9);
    CHECK(eval("100 - 30 - 20").asInt("") == 50);
    CHECK(eval("15 / 4").asInt("") == 3);           // // floor
    CHECK(eval("-7 + 10").asInt("") == 3);
    CHECK(eval("pi").asInt("") == 314);              // bare identifier
    CHECK(eval("pi() + 1").asInt("") == 315);        // pi() with explicit ()
    CHECK(eval("min(3, 1, 4, 1, 5, 9)").asInt("") == 1);
    CHECK(eval("max(3, 1, 4, 1, 5, 9)").asInt("") == 9);
    CHECK(eval("clamp(200, 0, 100)").asInt("") == 100);
    CHECK(eval("clamp(-50, 0, 100)").asInt("") == 0);
    CHECK(eval("clamp(42, 0, 100)").asInt("") == 42);
    CHECK(eval("max(1, min(10, 5))").asInt("") == 5);   // nested call
    // Operands above 256 are boxed Integers, not interned ones: each intermediate must stay rooted
    // while the next operand is evaluated.
    CHECK(eval("1000000 * 3000 + max(70000, 80000)").asInt("") == 3000080000);
    CHECK(eval("clamp(123456, 1000, 99999) - (500 + 500)").asInt("") == 98999);
    CHECK(eval("-(1000 - 3000) * 2").asInt("") == 4000);

    // ---- adversarial ----
    // unknown identifier
    CHECK_THROWS_MSG(eval("nope()"), "dsl: unknown 'nope'");
    CHECK_THROWS_MSG(eval("1 + nope"), "dsl: unknown 'nope'");
    // trailing input
    CHECK_THROWS_MSG(eval("1 + 2 3"), "dsl: trailing input");
    // unmatched paren, in a group and in a call
    CHECK_THROWS_MSG(eval("(1 + 2"), "dsl: expected ')'");
    CHECK_THROWS_MSG(eval("max(1, 2"), "dsl: expected ')' in call");
    // a missing operand, a character outside the language, empty input
    CHECK_THROWS_MSG(eval("1 +"), "dsl: expected expression");
    CHECK_THROWS_MSG(eval("1 $ 2"), "dsl: unexpected char '$'");
    CHECK_THROWS_MSG(eval(""), "dsl: expected expression");
    // Kirito UDF that throws propagates as a KiritoThrow carrying the thrown value
    env.define("kaboom", compile("Function(a): throw \"kaboom!\"\n"));
    CHECK(thrownPayload(vm, [&] { eval("1 + kaboom()"); }) == "kaboom!");
    // Integer division by zero throws from the Kirito // operator
    CHECK_THROWS_MSG(eval("10 / 0"), "integer division by zero");
    CHECK_THROWS_MSG(eval("10 / (5 - 5)"), "integer division by zero");

    return RUN_TESTS();
}
