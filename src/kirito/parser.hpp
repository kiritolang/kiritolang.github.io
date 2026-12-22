#ifndef KIRITO_PARSER_HPP
#define KIRITO_PARSER_HPP

#include <algorithm>
#include <cctype>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "ast.hpp"
#include "common.hpp"
#include "lexer.hpp"

namespace kirito {

// Recursive descent: statements at the top, expressions by precedence level
// (comparison < add < mul < unary < pow < primary), with ** right-associative — so -2**2 == -4
// and 2**3**2 == 512.
class Parser {
public:
    // Recursive-descent nesting bound: throw a clean "nested too deeply" error before the native
    // stack overflows. Sanitizer builds have far larger frames, so the parser would overflow long
    // before 2000 — cap much shallower there (this still admits any non-pathological program). It also
    // bounds the depth of any one function body, which the compiler relies on when it splices a body into
    // a caller (Compiler::inlineBlocked).
#if defined(KIRITO_SANITIZER_BUILD)
    static constexpr int kMaxParseDepth = 250;
#else
    static constexpr int kMaxParseDepth = 2000;
#endif
    explicit Parser(std::vector<Token> tokens) : toks_(std::move(tokens)) {}
    // With the newline-normalized source (from Lexer::source()): the parser then captures the verbatim
    // source text of every Function/class literal into its AST node (FunctionExpr/ClassStmt::source),
    // which is what makes those values serializable by default. For an expression embedded in an f-string,
    // `origin` is where its text starts in the file (its tokens carry file positions), and `startDepth` seeds
    // the nesting counter, so nested f-strings (`f"{f'{...}'}"`) accumulate toward kMaxParseDepth instead of
    // overflowing the native stack.
    Parser(std::vector<Token> tokens, std::string source, SourceSpan origin = SourceSpan{1, 1, 0}, int startDepth = 0)
        : toks_(std::move(tokens)), source_(std::move(source)), origin_(origin), exprDepth_(startDepth) {
        buildLineIndex();
    }

    ast::Program parseProgram() {
        ast::Program prog;
        while (!at(TokenType::EndOfFile)) {
            if (at(TokenType::Newline)) { advance(); continue; }
            prog.stmts.push_back(parseStatement());
        }
        return prog;
    }

private:
    const Token& peek() const { return toks_[pos_]; }
    const Token& peekAt(std::size_t k) const {
        return toks_[std::min(pos_ + k, toks_.size() - 1)];
    }
    bool at(TokenType t) const { return peek().type == t; }
    // True if the current token is an identifier with the given text — used for soft keywords
    // (`case`/`default`) that are only special in a specific syntactic position.
    bool atWord(const char* w) const { return at(TokenType::Identifier) && peek().text == w; }
    const Token& advance() { return toks_[pos_++]; }

    const Token& expect(TokenType t, const char* what) {
        if (!at(t)) throw KiritoError(std::string("expected ") + what, peek().span);
        return advance();
    }
    void expectStatementEnd() {
        if (at(TokenType::Newline)) { advance(); return; }
        if (at(TokenType::EndOfFile)) return;
        throw KiritoError("expected end of statement", peek().span);
    }

    // A simple statement (var/assign/expr/return) is normally newline-terminated, but when its
    // expression ended in an indented block (a Function literal), the closing dedent already
    // terminated it — so no trailing newline is required.
    void endSimpleStatement() {
        if (blockJustClosed_) { blockJustClosed_ = false; return; }
        expectStatementEnd();
    }

    ast::StmtPtr parseStatement() {
        blockJustClosed_ = false;
        switch (peek().type) {
            case TokenType::KwVar: { return parseVarDecl(); } break;
            case TokenType::KwIf: { return parseIf(); } break;
            case TokenType::KwWhile: { return parseWhile(); } break;
            case TokenType::KwFor: { return parseFor(); } break;
            case TokenType::KwTry: { return parseTry(); } break;
            case TokenType::KwThrow: { return parseThrow(); } break;
            case TokenType::KwSwitch: { return parseSwitch(); } break;
            case TokenType::KwClass: { return parseClass(); } break;
            case TokenType::KwWith: { return parseWith(); } break;
            case TokenType::KwReturn: { return parseReturn(); } break;
            case TokenType::KwPass: {
                auto node = std::make_unique<ast::PassStmt>();
                node->span = advance().span;
                expectStatementEnd();
                return node;
            } break;
            case TokenType::KwTodo: {
                auto node = std::make_unique<ast::TodoStmt>();
                node->span = advance().span;
                if (at(TokenType::String)) node->message = advance().text;  // optional reminder
                expectStatementEnd();
                return node;
            } break;
            case TokenType::KwDiscard: {
                auto node = std::make_unique<ast::DiscardStmt>();
                node->span = advance().span;
                node->expr = parseExpr();
                endSimpleStatement();
                return node;
            } break;
            case TokenType::KwAssert: {
                auto node = std::make_unique<ast::AssertStmt>();
                node->span = advance().span;
                node->cond = parseExpr();
                if (at(TokenType::Comma)) { advance(); node->message = parseExpr(); }
                endSimpleStatement();
                return node;
            } break;
            case TokenType::KwBreak: {
                auto node = std::make_unique<ast::BreakStmt>();
                node->span = advance().span;
                if (loopDepth_ == 0) throw KiritoError("'break' outside loop", node->span);
                expectStatementEnd();
                return node;
            } break;
            case TokenType::KwContinue: {
                auto node = std::make_unique<ast::ContinueStmt>();
                node->span = advance().span;
                if (loopDepth_ == 0) throw KiritoError("'continue' outside loop", node->span);
                expectStatementEnd();
                return node;
            } break;
            default: { break; }
        }

        SourceSpan span = peek().span;
        auto expr = parseTargetElement();
        if (at(TokenType::Comma)) {
            // A comma sequence at statement level: unpack targets (`a, b = ...`) or a bare tuple.
            auto tup = std::make_unique<ast::TupleExpr>();
            tup->span = span;
            tup->elems.push_back(std::move(expr));
            while (at(TokenType::Comma)) {
                advance();
                if (at(TokenType::Assign) || at(TokenType::Newline) ||
                    at(TokenType::EndOfFile) || at(TokenType::Dedent)) break;  // trailing comma
                tup->elems.push_back(parseTargetElement());
            }
            expr = std::move(tup);
        }
        if (at(TokenType::Assign)) {
            if (expr->exprKind() == ast::ExprKind::Star) rejectLoneStar(1, 0, expr->span);
            if (const auto* tup = dynamic_cast<const ast::TupleExpr*>(expr.get()); tup && tup->elems.size() == 1 &&
                tup->elems[0]->exprKind() == ast::ExprKind::Star)
                rejectLoneStar(1, 0, tup->elems[0]->span);
            advance();
            auto value = parseValueSeq();
            endSimpleStatement();
            auto node = std::make_unique<ast::AssignStmt>();
            node->span = span;
            if (auto* nameTgt = dynamic_cast<ast::NameExpr*>(expr.get()))
                labelFunction(nameTgt->name, value.get());
            node->target = std::move(expr);
            node->value = std::move(value);
            return node;
        }
        endSimpleStatement();
        auto node = std::make_unique<ast::ExprStmt>();
        node->span = span;
        node->expr = std::move(expr);
        return node;
    }

    // One element of a statement-level target list: a normal expression or a `*target`.
    ast::ExprPtr parseTargetElement() {
        if (at(TokenType::Star)) {
            auto star = std::make_unique<ast::StarExpr>();
            star->span = advance().span;
            star->inner = parseExpr();
            return star;
        }
        return parseExpr();
    }

    ast::StmtPtr parseSwitch() {
        auto node = std::make_unique<ast::SwitchStmt>();
        node->span = advance().span;  // 'switch'
        node->subject = parseExpr();
        expect(TokenType::Colon, "':' after the switch subject");
        expect(TokenType::Newline, "a newline before the switch body");
        expect(TokenType::Indent, "an indented switch body");
        // The body is a sequence of `case ...:` arms and an optional trailing `default:`. `case` and
        // `default` are soft keywords: matched here as identifiers so they remain usable as names
        // (e.g. a `default` parameter) outside a switch.
        while (!at(TokenType::Dedent) && !at(TokenType::EndOfFile)) {
            if (at(TokenType::Newline)) { advance(); continue; }
            if (atWord("case")) {
                advance();
                ast::CaseClause clause;
                clause.values.push_back(parseExpr());
                while (at(TokenType::Comma)) {
                    advance();
                    if (at(TokenType::Colon)) break;   // one trailing comma, as in every comma list
                    clause.values.push_back(parseExpr());
                }
                clause.body = parseBlock();
                node->cases.push_back(std::move(clause));
            } else if (atWord("default")) {
                if (node->hasDefault) throw KiritoError("a switch can have only one 'default'", peek().span);
                advance();
                node->hasDefault = true;
                node->defaultBody = parseBlock();
            } else {
                throw KiritoError("expected 'case' or 'default' in switch body", peek().span);
            }
        }
        expect(TokenType::Dedent, "a dedent to close the switch body");
        blockJustClosed_ = true;   // the body is never empty: its first token is a `case` or `default`, or an error
        return node;
    }

    ast::StmtPtr parseTry() {
        auto node = std::make_unique<ast::TryStmt>();
        node->span = advance().span;  // 'try'
        node->body = parseBlock();
        while (at(TokenType::KwCatch)) {
            ast::CatchClause clause;
            clause.span = peek().span;
            advance();
            if (!at(TokenType::Colon) && !at(TokenType::KwAs)) clause.type = parseExpr();
            if (at(TokenType::KwAs)) {
                advance();
                clause.name = expect(TokenType::Identifier, "a name after 'as'").text;
            }
            clause.body = parseBlock();
            node->handlers.push_back(std::move(clause));
        }
        if (at(TokenType::KwFinally)) {
            advance();
            node->hasFinally = true;
            node->finallyBody = parseBlock();
        }
        if (node->handlers.empty() && !node->hasFinally)
            throw KiritoError("'try' needs at least one 'catch' or a 'finally'", node->span);
        return node;
    }

    ast::StmtPtr parseClass() {
        auto node = std::make_unique<ast::ClassStmt>();
        std::size_t startTok = pos_;                    // the 'class' keyword — start of the construct
        node->span = advance().span;  // 'class'
        node->name = expect(TokenType::Identifier, "a class name").text;
        if (at(TokenType::LParen)) {
            advance();
            node->base = parseExpr();
            expect(TokenType::RParen, "')' after base class");
        }
        // A class body is no loop and no function, wherever the class stands: a `break`, `continue` or `return`
        // in it has nothing to leave.
        const int savedLoop = loopDepth_, savedFunc = funcDepth_;
        loopDepth_ = funcDepth_ = 0;
        node->body = parseBlock();
        loopDepth_ = savedLoop;
        funcDepth_ = savedFunc;
        node->source = captureSource(startTok);  // verbatim text, for serialization
        return node;
    }

    ast::StmtPtr parseWith() {
        auto node = std::make_unique<ast::WithStmt>();
        node->span = advance().span;  // 'with'
        node->context = parseExpr();
        if (at(TokenType::KwAs)) {
            advance();
            node->name = expect(TokenType::Identifier, "a name after 'as'").text;
        }
        node->body = parseBlock();
        return node;
    }

    ast::StmtPtr parseThrow() {
        auto node = std::make_unique<ast::ThrowStmt>();
        node->span = advance().span;  // 'throw'
        node->value = parseExpr();
        endSimpleStatement();
        return node;
    }

    ast::StmtPtr parseReturn() {
        auto node = std::make_unique<ast::ReturnStmt>();
        node->span = advance().span;  // 'return'
        if (funcDepth_ == 0) throw KiritoError("'return' outside function", node->span);
        if (!at(TokenType::Newline) && !at(TokenType::EndOfFile))
            node->value = parseValueSeq();  // `return a, b` packs into a List
        endSimpleStatement();
        return node;
    }

    // If `value` is a Function literal bound to a single name (`var NAME = Function(...)`,
    // `NAME = Function(...)`, or a class method), record the name on it so a traceback can label the
    // frame. Cosmetic only — name resolution never reads it.
    static void labelFunction(const std::string& name, ast::Expr* value) {
        if (auto* fn = dynamic_cast<ast::FunctionExpr*>(value))
            if (fn->name.empty()) fn->name = name;
    }

    ast::StmtPtr parseVarDecl() {
        SourceSpan span = advance().span;  // 'var'
        auto node = std::make_unique<ast::VarDeclStmt>();
        node->span = span;
        node->forceUnpack = parseTargetNameList(node->names, node->starIndex, "a name after 'var'");
        expect(TokenType::Assign, "'=' in var declaration");
        node->init = parseValueSeq();
        if (node->names.size() == 1 && node->starIndex == -1 && !node->forceUnpack)
            labelFunction(node->names[0], node->init.get());
        endSimpleStatement();
        return node;
    }

    // Parse a comma-separated list of (optionally one starred) names, used by `var` and `for`.
    // Returns true iff a TRAILING comma closed the list (`a,` before `=`/`in`). A trailing comma after
    // a single name is a 1-element unpack request (`var a, = x`), which the caller flags as forceUnpack
    // so it matches the bare `a, = x` rather than silently binding the whole iterable.
    bool parseTargetNameList(std::vector<std::string>& names, int& starIndex, const char* what) {
        SourceSpan starSpan{};
        bool trailingComma = false;
        while (true) {
            if (at(TokenType::Star)) {
                if (starIndex != -1) throw KiritoError("two starred targets in assignment", peek().span);
                starSpan = advance().span;
                starIndex = static_cast<int>(names.size());
            }
            names.push_back(expect(TokenType::Identifier, what).text);
            if (!at(TokenType::Comma)) break;
            advance();
            if (at(TokenType::Assign) || at(TokenType::KwIn)) { trailingComma = true; break; }
        }
        rejectLoneStar(names.size(), starIndex, starSpan);
        return trailingComma;
    }

    // A starred target takes what the targets beside it leave: alone (`var *a = x`, `*a = x`, `for *a in xs`) it
    // would only copy the iterable, so it is an error. The one check for every target list.
    static void rejectLoneStar(std::size_t targets, int starIndex, SourceSpan star) {
        if (starIndex != -1 && targets == 1)
            throw KiritoError("a starred target needs at least one other target beside it", star);
    }

    // Parse a value position that may pack: `e` or `e, e, ...` (a tuple, evaluated to a List).
    ast::ExprPtr parseValueSeq() {
        SourceSpan span = peek().span;
        auto first = parseExpr();
        // A block-bodied Function literal self-terminates at its dedent (like endSimpleStatement), so a
        // following `,` begins the NEXT statement and must not comma-pack the function value (A02-1).
        if (!at(TokenType::Comma) || blockJustClosed_) return first;
        // A bare comma right after an INLINE-bodied function literal reads ambiguously: the `, b` in
        // `var f = Function(): return a, b` was silently absorbed into a top-level pack, binding f to
        // the List [<function>, b] (and the function returning only `a`). Inline functions don't pack —
        // reject it with a clear diagnostic. (A call-arg or bracketed list, which delimit, are fine and
        // don't go through parseValueSeq; wrap the function in [ ] if a List of it and more is intended.)
        rejectInlineFnPack(*first);
        auto tup = std::make_unique<ast::TupleExpr>();
        tup->span = span;
        tup->elems.push_back(std::move(first));
        while (at(TokenType::Comma)) {
            advance();
            if (at(TokenType::Newline) || at(TokenType::EndOfFile) || at(TokenType::Dedent)) break;
            auto elem = parseExpr();
            if (at(TokenType::Comma)) rejectInlineFnPack(*elem);  // a mid-pack inline fn is just as ambiguous
            tup->elems.push_back(std::move(elem));
        }
        return tup;
    }

    // Reject a comma-pack whose element is a bare inline-bodied function literal (see parseValueSeq).
    void rejectInlineFnPack(const ast::Expr& e) {
        if (const auto* fn = dynamic_cast<const ast::FunctionExpr*>(&e); fn && fn->inlineBody)
            throw KiritoError("an inline function cannot be comma-packed here (its trailing comma is "
                              "ambiguous); use an indented block body, or wrap it in a List with [ ]",
                              e.span);
    }

    ast::Block parseBlock() {
        expect(TokenType::Colon, "':'");
        return parseIndentedSuite();
    }

    // The ':'-introduced indented block, after the colon has been consumed.
    ast::Block parseIndentedSuite() {
        // Nested blocks (if/while/for/...) recurse through here; share the expression depth budget so a
        // pathologically deep indentation pyramid throws instead of overflowing the stack (parsing AND
        // the recursive AST teardown that follows).
        DepthGuard g(exprDepth_, peek().span);
        expect(TokenType::Newline, "a newline before an indented block");
        expect(TokenType::Indent, "an indented block");
        ast::Block body;
        while (!at(TokenType::Dedent) && !at(TokenType::EndOfFile)) {
            if (at(TokenType::Newline)) { advance(); continue; }
            body.push_back(parseStatement());
        }
        expect(TokenType::Dedent, "a dedent to close the block");
        blockJustClosed_ = true;  // the dedent self-terminates an enclosing simple statement
        return body;
    }

    ast::StmtPtr parseIf() {
        auto node = std::make_unique<ast::IfStmt>();
        node->span = advance().span;  // 'if'
        {
            auto cond = parseExpr();
            auto body = parseBlock();
            node->branches.emplace_back(std::move(cond), std::move(body));
        }
        while (at(TokenType::KwElif)) {
            advance();
            auto cond = parseExpr();
            auto body = parseBlock();
            node->branches.emplace_back(std::move(cond), std::move(body));
        }
        if (at(TokenType::KwElse)) {
            advance();
            node->orelse = parseBlock();
        }
        return node;
    }

    ast::StmtPtr parseWhile() {
        auto node = std::make_unique<ast::WhileStmt>();
        node->span = advance().span;  // 'while'
        node->cond = parseExpr();
        ++loopDepth_;
        node->body = parseBlock();
        --loopDepth_;
        return node;
    }

    ast::StmtPtr parseFor() {
        auto node = std::make_unique<ast::ForStmt>();
        node->span = advance().span;  // 'for'
        node->forceUnpack = parseTargetNameList(node->vars, node->starIndex, "a loop variable");
        expect(TokenType::KwIn, "'in'");
        node->iterable = parseExpr();
        ++loopDepth_;
        node->body = parseBlock();
        --loopDepth_;
        return node;
    }

    // Bound recursion depth so pathological source (deeply nested parens/lists/calls/operators)
    // throws a clean error instead of overflowing the native stack while parsing. RAII so every
    // exit path (including thrown errors) decrements.
    struct DepthGuard {
        int& d;
        explicit DepthGuard(int& depth, SourceSpan span) : d(depth) {
            if (++d > kMaxParseDepth) throw KiritoError("expression nested too deeply", span);
        }
        ~DepthGuard() { --d; }
    };
    // The operator/postfix loops below build LEFT-deep trees iteratively (a[0][1]..., 1+1+1+...), so a
    // single long chain never trips DepthGuard's recursion bound yet still produces a tree that deep —
    // which then overflows the native stack when the unique_ptr children cascade at teardown. ChainDepth
    // makes each chain link count toward the same budget (and nested chains compound through it), so a
    // pathological chain throws "expression nested too deeply" at parse time instead. The whole
    // accumulated count is released at scope exit (RAII, exception-safe).
    struct ChainDepth {
        int& d; int n = 0;
        explicit ChainDepth(int& depth) : d(depth) {}
        ChainDepth(const ChainDepth&) = delete;
        ChainDepth& operator=(const ChainDepth&) = delete;
        void step(SourceSpan span) {
            if (++d > kMaxParseDepth) throw KiritoError("expression nested too deeply", span);
            ++n;
        }
        ~ChainDepth() { d -= n; }
    };

    ast::ExprPtr parseExpr() {
        DepthGuard g(exprDepth_, peek().span);
        // Clear any stale "a block just closed" flag left by a PRECEDING nested suite (e.g. an if-body
        // before an `elif` condition, a case body before the next `case`, a try body before `catch`).
        // A block-bodied Function literal parsed *within* this expression re-sets it, so the
        // continuation guards still stop a next-line `(`/`,`/`.`/operator from gluing onto it (A02-1).
        blockJustClosed_ = false;
        return parseConditional();
    }

    // `then if cond else orelse` — the conditional expression, lowest precedence. The else-branch
    // recurses, so `a if c1 else b if c2 else c` is right-associative: a if c1 else (b if c2 else c).
    ast::ExprPtr parseConditional() {
        auto value = parseOr();
        // A block-bodied Function literal (or other indented suite) self-terminates its statement at
        // the closing dedent — just like endSimpleStatement. A following `if` therefore begins the
        // NEXT statement (e.g. the common `var f = Function(): ...` then `if argmain:` idiom) and must
        // not be swallowed as a ternary continuation of the function value.
        if (!at(TokenType::KwIf) || blockJustClosed_) return value;
        // The else-branch recurses here directly (not via parseExpr), so guard the chain depth to
        // keep a pathologically long `a if c else a if c else ...` from overflowing the native stack.
        DepthGuard g(exprDepth_, peek().span);
        auto node = std::make_unique<ast::ConditionalExpr>();
        node->span = advance().span;               // consume `if`
        node->then = std::move(value);
        node->cond = parseOr();
        expect(TokenType::KwElse, "'else' in a conditional expression");
        node->orelse = parseConditional();
        return node;
    }

    ast::ExprPtr parseOr() {
        ChainDepth cd(exprDepth_);
        auto left = parseAnd();
        while (at(TokenType::KwOr) && !blockJustClosed_) {
            cd.step(peek().span);
            SourceSpan span = advance().span;
            left = logical(std::move(left), /*isAnd=*/false, parseAnd(), span);
        }
        return left;
    }

    ast::ExprPtr parseAnd() {
        ChainDepth cd(exprDepth_);
        auto left = parseNot();
        while (at(TokenType::KwAnd) && !blockJustClosed_) {
            cd.step(peek().span);
            SourceSpan span = advance().span;
            left = logical(std::move(left), /*isAnd=*/true, parseNot(), span);
        }
        return left;
    }

    ast::ExprPtr parseNot() {
        if (at(TokenType::KwNot)) {
            DepthGuard g(exprDepth_, peek().span);  // bound deep `not not ... x` chains
            SourceSpan span = advance().span;
            auto node = std::make_unique<ast::UnaryExpr>();
            node->span = span;
            node->op = UnOp::Not;
            node->operand = parseNot();
            return node;
        }
        return parseComparison();
    }

    // Detect a comparison-family operator at the cursor (==, !=, <, <=, >, >=, in, not in) without
    // consuming it. Kirito comparisons do NOT chain (see parseComparison), so we need to peek for a
    // second one to reject it.
    bool comparisonOpAhead() const {
        switch (peek().type) {
            case TokenType::EqEq: case TokenType::NotEq:
            case TokenType::Lt: case TokenType::Le:
            case TokenType::Gt: case TokenType::Ge:
            case TokenType::KwIn: return true;
            case TokenType::KwNot: return peekAt(1).type == TokenType::KwIn;
            default: return false;
        }
    }

    ast::ExprPtr parseComparison() {
        ChainDepth cd(exprDepth_);
        auto left = parseAdd();
        if (blockJustClosed_) return left;  // a block-fn's dedent terminates the statement (A02-1)
        BinOp op;
        SourceSpan span;
        if (at(TokenType::KwIn)) {
            op = BinOp::In;
            span = advance().span;
        } else if (at(TokenType::KwNot) && peekAt(1).type == TokenType::KwIn) {
            op = BinOp::NotIn;
            span = advance().span;
            advance();
        } else {
            switch (peek().type) {
                case TokenType::EqEq: { op = BinOp::Eq; } break;
                case TokenType::NotEq: { op = BinOp::Ne; } break;
                case TokenType::Lt: { op = BinOp::Lt; } break;
                case TokenType::Le: { op = BinOp::Le; } break;
                case TokenType::Gt: { op = BinOp::Gt; } break;
                case TokenType::Ge: { op = BinOp::Ge; } break;
                default: { return left; } break;
            }
            span = advance().span;
        }
        cd.step(span);
        left = binary(std::move(left), op, parseAdd(), span);
        // Reject a chained comparison — `a < b < c`, `1 == 1 == 1`, `x in y in z`. Unlike Python, Kirito
        // comparisons are non-chaining: `a < b < c` would otherwise parse as `(a < b) < c` and compare a
        // Bool. Require the conditions be joined explicitly with `and`/`or`.
        if (!blockJustClosed_ && comparisonOpAhead()) {
            throw KiritoError("chained comparison is not allowed; connect the conditions with 'and'/'or' "
                              "(e.g. 'a < b and b < c')", peek().span);
        }
        return left;
    }

    ast::ExprPtr parseAdd() {
        ChainDepth cd(exprDepth_);
        auto left = parseMul();
        while ((at(TokenType::Plus) || at(TokenType::Minus)) && !blockJustClosed_) {
            BinOp op = at(TokenType::Plus) ? BinOp::Add : BinOp::Sub;
            SourceSpan span = advance().span;
            cd.step(span);
            left = binary(std::move(left), op, parseMul(), span);
        }
        return left;
    }

    ast::ExprPtr parseMul() {
        ChainDepth cd(exprDepth_);
        auto left = parseUnary();
        while ((at(TokenType::Star) || at(TokenType::Slash) ||
                at(TokenType::SlashSlash) || at(TokenType::Percent)) && !blockJustClosed_) {
            BinOp op = at(TokenType::Star)       ? BinOp::Mul
                     : at(TokenType::Slash)      ? BinOp::Div
                     : at(TokenType::SlashSlash) ? BinOp::FloorDiv
                                                 : BinOp::Mod;
            SourceSpan span = advance().span;
            cd.step(span);
            left = binary(std::move(left), op, parseUnary(), span);
        }
        return left;
    }

    ast::ExprPtr parseUnary() {
        if (at(TokenType::Minus)) {
            DepthGuard g(exprDepth_, peek().span);  // bound deep unary chains (---...---1)
            SourceSpan span = advance().span;
            if (auto smallest = negatedSmallestInteger(span)) return smallest;
            auto node = std::make_unique<ast::UnaryExpr>();
            node->span = span;
            node->op = UnOp::Neg;
            node->operand = parseUnary();
            return node;
        }
        return parsePow();
    }

    ast::ExprPtr parsePow() {
        auto base = parsePostfix();
        if (at(TokenType::StarStar) && !blockJustClosed_) {
            DepthGuard g(exprDepth_, peek().span);  // ** is right-recursive (2**2**2**...): bound it
            SourceSpan span = advance().span;
            // Right-associative, and the exponent may itself be unary (2 ** -1).
            return binary(std::move(base), BinOp::Pow, parseUnary(), span);
        }
        return base;
    }

    // Postfix (call, index, member) binds tighter than **: f()**2 == (f())**2.
    ast::ExprPtr parsePostfix() {
        ChainDepth cd(exprDepth_);
        auto expr = parsePrimary();
        while (true) {
            // A block-bodied Function literal self-terminates at its dedent, so a leading `(`/`[`/`.` on
            // the next line begins a NEW statement — don't glue it into a call/index/member (A02-1).
            if (blockJustClosed_) break;
            if (!at(TokenType::LParen) && !at(TokenType::LBracket) && !at(TokenType::Dot)) break;
            cd.step(peek().span);   // each call/index/member link deepens the tree by one
            if (at(TokenType::LParen)) {
                SourceSpan span = advance().span;
                auto call = std::make_unique<ast::CallExpr>();
                call->span = span;
                call->callee = std::move(expr);
                Bracketed inCall(bracketDepth_);
                if (!at(TokenType::RParen)) {
                    call->args.push_back(parseArg());
                    while (at(TokenType::Comma)) {
                        advance();
                        if (at(TokenType::RParen)) break;   // one trailing comma
                        call->args.push_back(parseArg());
                        // Which parameter a positional argument after a keyword binds is ambiguous: an error before
                        // anything runs, for every call (an InlineFunction call already was one).
                        if (call->args.back().name.empty() && !call->args[call->args.size() - 2].name.empty())
                            throw KiritoError("positional argument follows keyword argument", call->args.back().value->span);
                    }
                }
                expect(TokenType::RParen, "')' to close the call");
                expr = std::move(call);
            } else if (at(TokenType::LBracket)) {
                SourceSpan span = advance().span;
                Bracketed inIndex(bracketDepth_);
                if (at(TokenType::RBracket))   // an empty subscript `obj[]` has no index
                    throw KiritoError("expected an index expression inside '[ ]'", span);
                // Parse ONE comma-separated subscript element: an index expression, OR a slice
                // (start:stop:step) which becomes a SliceExpr with a NULL object (a slice LITERAL the
                // compiler turns into a Slice value key). `...` and `None` are ordinary literal indices.
                auto parseElem = [&]() -> ast::ExprPtr {
                    ast::ExprPtr s, e, st;
                    bool slice = false;
                    if (!at(TokenType::Colon) && !at(TokenType::RBracket) && !at(TokenType::Comma))
                        s = parseExpr();
                    if (at(TokenType::Colon)) {
                        slice = true;
                        advance();
                        if (!at(TokenType::Colon) && !at(TokenType::RBracket) && !at(TokenType::Comma))
                            e = parseExpr();
                        if (at(TokenType::Colon)) {
                            advance();
                            if (!at(TokenType::RBracket) && !at(TokenType::Comma))
                                st = parseExpr();
                        }
                    }
                    if (!slice) {
                        if (!s) throw KiritoError("expected an index or slice inside '[ ]'", span);
                        return s;
                    }
                    auto sl = std::make_unique<ast::SliceExpr>();
                    sl->span = span;
                    sl->object = nullptr;   // slice literal -> MakeSlice
                    sl->start = std::move(s); sl->stop = std::move(e); sl->step = std::move(st);
                    return sl;
                };
                std::vector<ast::ExprPtr> elems;
                elems.push_back(parseElem());
                while (at(TokenType::Comma)) {
                    advance();
                    if (at(TokenType::RBracket)) break;   // one trailing comma: `x[i,]` is `x[i]`
                    elems.push_back(parseElem());
                }
                expect(TokenType::RBracket, "']' to close the index");
                if (elems.size() == 1 && elems[0]->exprKind() == ast::ExprKind::Slice
                    && static_cast<ast::SliceExpr&>(*elems[0]).object == nullptr) {
                    // Single-axis slice `obj[a:b:c]`: attach the object and keep the existing GetSlice
                    // path (unchanged dispatch for String/List/Bytes/Tensor/Range). The `object==nullptr`
                    // guard is load-bearing: a *nested* slice used as a key (`d[p[1:]]`) already carries
                    // its own object (`p`), so it must stay an ordinary index — not be re-parented onto `d`.
                    auto& sl = static_cast<ast::SliceExpr&>(*elems[0]);
                    sl.object = std::move(expr);
                    expr = std::move(elems[0]);
                } else {
                    // A single index, OR a multi-axis subscript (any comma, or any slice past axis 0):
                    // each slice element is a Slice value key, dispatched through getItem.
                    auto node = std::make_unique<ast::IndexExpr>();
                    node->span = span;
                    node->object = std::move(expr);
                    node->indices = std::move(elems);
                    expr = std::move(node);
                }
            } else if (at(TokenType::Dot)) {
                SourceSpan span = advance().span;
                auto node = std::make_unique<ast::MemberExpr>();
                node->span = span;
                node->object = std::move(expr);
                node->name = parseMemberName();
                expr = std::move(node);
            } else {
                break;
            }
        }
        return expr;
    }

    // One call argument: `name = value` (named) or a bare expression (positional).
    ast::Arg parseArg() {
        ast::Arg arg;
        if (peek().type == TokenType::Identifier && peekAt(1).type == TokenType::Assign) {
            arg.name = advance().text;  // the name
            advance();                  // '='
        }
        arg.value = parseExpr();
        return arg;
    }

    // One parameter: name [: Type] [= default].
    // A member name after '.': normally an identifier, but a keyword spelling is also valid as an
    // attribute (e.g. set.discard(), obj.type) — the token still carries its text. This keeps
    // language keywords from colliding with method/attribute names.
    std::string parseMemberName() {
        const Token& t = peek();
        // A member name is an identifier or a keyword used as an attribute (set.discard(), obj.type) —
        // the keyword token carries its spelling as text. A String/Number *literal* token also carries
        // text (so `obj."foo"` must NOT sneak through as `obj.foo`), so exclude the literal token types
        // explicitly instead of sniffing text[0].
        bool isLiteral = t.type == TokenType::String || t.type == TokenType::FString ||
                         t.type == TokenType::Integer || t.type == TokenType::Float;
        if (!isLiteral && !t.text.empty()) {
            char c0 = t.text[0];
            if (t.type == TokenType::Identifier || c0 == '_' || std::isalpha(static_cast<unsigned char>(c0)))
                return advance().text;
        }
        throw KiritoError("expected a member name after '.'", peek().span);
    }

    // A single type/class name: an identifier, or one of the built-in types named by a keyword.
    std::string parseTypeName(const char* what) {
        if (at(TokenType::KwNone)) { advance(); return "None"; }
        if (at(TokenType::KwFunction)) { advance(); return "Function"; }
        return expect(TokenType::Identifier, what).text;
    }

    // A type annotation: a single type name (`Integer`), or a bracketed UNION of two or more
    // (`[Integer, Float]`). A value satisfies a union if it matches any member. The bracket form must
    // name at least one type and may not repeat a member (both are loud parse errors — there is no
    // silent normalization, and there is no `Any`: to accept anything you omit the annotation).
    ast::AnnList parseTypeAnnotation(const char* what) {
        ast::AnnList ann;
        if (at(TokenType::LBracket)) {
            auto lb = advance().span;  // '['
            if (at(TokenType::RBracket))
                throw KiritoError("a type annotation must name at least one type", lb);
            while (true) {
                std::string t = parseTypeName("a type name inside the union");
                for (const auto& seen : ann)
                    if (seen == t)
                        throw KiritoError("duplicate type '" + t + "' in a union annotation", peek().span);
                ann.push_back(std::move(t));
                if (!at(TokenType::Comma)) break;
                advance();
                if (at(TokenType::RBracket)) break;   // one trailing comma
            }
            expect(TokenType::RBracket, "']' to close the union annotation");
        } else {
            ann.push_back(parseTypeName(what));
        }
        return ann;
    }

    ast::Param parseParam() {
        ast::Param p;
        p.name = expect(TokenType::Identifier, "a parameter name").text;
        if (at(TokenType::Colon)) {
            advance();
            p.annotation = parseTypeAnnotation("a type name after ':'");
        }
        if (at(TokenType::Assign)) {
            advance();
            p.defaultValue = parseExpr();
        }
        return p;
    }

    ast::ExprPtr parseFunction() {
        auto node = std::make_unique<ast::FunctionExpr>();
        std::size_t startTok = pos_;                    // the 'Function'/'InlineFunction' keyword — literal start
        node->mustInline = at(TokenType::KwInlineFunction);
        node->span = advance().span;  // 'Function' or 'InlineFunction'
        expect(TokenType::LParen, "'(' after Function");
        bool seenDefault = false;
        if (!at(TokenType::RParen)) {
            while (true) {
                auto pspan = peek().span;                 // the parameter name, for a precise diagnostic
                ast::Param p = parseParam();
                // A duplicate parameter name is a hard parse error (like Python's SyntaxError), not a
                // warn-and-run: a duplicate would desync the resolver's slot layout from the runtime
                // frame layout (wrong-slot reads / an assertion abort), so reject it up front.
                for (const auto& q : node->params)
                    if (q.name == p.name)
                        throw KiritoError("duplicate parameter name '" + p.name + "'", pspan);
                if (p.defaultValue) seenDefault = true;
                else if (seenDefault)
                    throw KiritoError("non-default parameter '" + p.name +
                                      "' follows a default parameter", peek().span);
                node->params.push_back(std::move(p));
                if (!at(TokenType::Comma)) break;
                advance();
                if (at(TokenType::RParen)) break;   // one trailing comma
            }
        }
        expect(TokenType::RParen, "')' after parameters");
        if (at(TokenType::Arrow)) {
            advance();
            node->returnAnnotation = parseTypeAnnotation("a return type after '->'");
        }
        expect(TokenType::Colon, "':' after Function parameters");
        // A function body is its own break/continue/return context: a loop outside the function
        // does not extend into it, and return becomes valid.
        int savedLoop = loopDepth_;
        loopDepth_ = 0;
        ++funcDepth_;
        if (at(TokenType::Newline)) {
            node->body = parseIndentedSuite();  // block body
        } else {
            // Inline body: one statement on the same line, e.g. Function(x): return x * x. It is a
            // RESTRICTED single statement (see parseInlineStatement) — return/pass/todo/throw/discard/
            // assert, a bare expression, or an assignment; a `var`/`if`/loop needs a block body.
            node->inlineBody = true;
            node->body.push_back(parseInlineStatement());
        }
        --funcDepth_;
        loopDepth_ = savedLoop;
        node->source = captureSource(startTok);  // verbatim text, for serialization
        // An INLINE body may have been written across physical lines because it sits inside a
        // (`/`[`/`{` — where the lexer suppresses newlines (line continuation). captureSource slices
        // that text WITHOUT the enclosing bracket, so serde re-parsing it standalone (at paren depth 0)
        // would see the now-significant newline and fail (A01-1). Wrap an inline literal's source in
        // parens to restore exactly the newline suppression it was parsed under. A block body must NOT
        // be wrapped (its Indents would be suppressed) — and a block body can never appear inside
        // brackets anyway, so an inline literal is the only across-lines case. No text (a Parser given no source)
        // stays empty: "()" would claim a source.
        if (node->inlineBody && !node->source.empty()) node->source = "(" + node->source + ")";
        return node;
    }

    // A single statement for an inline function body. Unlike parseStatement it does not consume a
    // statement terminator, so the enclosing context (e.g. a call's argument list) continues.
    ast::StmtPtr parseInlineStatement() {
        switch (peek().type) {
            case TokenType::KwReturn: {
                auto node = std::make_unique<ast::ReturnStmt>();
                node->span = advance().span;
                if (!at(TokenType::Newline) && !at(TokenType::EndOfFile) && !at(TokenType::Comma) &&
                    !at(TokenType::RParen) && !at(TokenType::RBracket) && !at(TokenType::RBrace))
                    node->value = parseExpr();
                return node;
            } break;
            case TokenType::KwPass: {
                auto node = std::make_unique<ast::PassStmt>();
                node->span = advance().span;
                return node;
            } break;
            case TokenType::KwTodo: {
                auto node = std::make_unique<ast::TodoStmt>();
                node->span = advance().span;
                if (at(TokenType::String)) node->message = advance().text;  // optional reminder
                return node;
            } break;
            case TokenType::KwThrow: {
                auto node = std::make_unique<ast::ThrowStmt>();
                node->span = advance().span;
                node->value = parseExpr();
                return node;
            } break;
            case TokenType::KwDiscard: {   // `discard EXPR` — the analyzer recommends it inside inline bodies (A01-4)
                auto node = std::make_unique<ast::DiscardStmt>();
                node->span = advance().span;
                node->expr = parseExpr();
                return node;
            } break;
            case TokenType::KwAssert: {
                auto node = std::make_unique<ast::AssertStmt>();
                node->span = advance().span;
                node->cond = parseExpr();
                if (at(TokenType::Comma) && bracketDepth_ == 0) { advance(); node->message = parseExpr(); }
                return node;
            } break;
            default: {
                SourceSpan span = peek().span;
                auto expr = parseExpr();
                if (at(TokenType::Assign)) {
                    advance();
                    auto node = std::make_unique<ast::AssignStmt>();
                    node->span = span;
                    node->target = std::move(expr);
                    node->value = parseExpr();
                    return node;
                }
                auto node = std::make_unique<ast::ExprStmt>();
                node->span = span;
                node->expr = std::move(expr);
                return node;
            } break;
        }
    }

    ast::ExprPtr parsePrimary() {
        const Token& t = peek();
        switch (t.type) {
            case TokenType::Integer: {
                advance();
                return literal(intLiteral(t), t.span);
            } break;
            case TokenType::Float: {
                advance();
                // A literal too large for a double is +inf (the token is unsigned; a '-' is a unary op).
                return literal(parseDouble(t.text), t.span);
            } break;
            case TokenType::String: {
                advance();
                return literal(t.text, t.span);
            } break;
            case TokenType::FString: {
                advance();
                return parseFString(t);
            } break;
            case TokenType::KwTrue: { advance(); return literal(true, t.span); } break;
            case TokenType::KwFalse: { advance(); return literal(false, t.span); } break;
            case TokenType::KwNone: { advance(); return literal(std::monostate{}, t.span); } break;
            case TokenType::Ellipsis: { advance(); return literal(ast::EllipsisTag{}, t.span); } break;
            case TokenType::KwFunction: { return parseFunction(); } break;
            case TokenType::KwInlineFunction: { return parseFunction(); } break;
            case TokenType::Identifier: {
                advance();
                auto node = std::make_unique<ast::NameExpr>();
                node->span = t.span;
                node->name = t.text;
                return node;
            } break;
            case TokenType::LParen: {
                advance();
                Bracketed inParens(bracketDepth_);
                auto e = parseExpr();
                expect(TokenType::RParen, "')'");
                return e;
            } break;
            case TokenType::LBracket: { return parseListLiteral(); } break;
            case TokenType::LBrace: { return parseBraceLiteral(); } break;
            default: {
                throw KiritoError("expected an expression", t.span);
            } break;
        }
    }

    ast::ExprPtr parseListLiteral() {
        auto node = std::make_unique<ast::ListLiteral>();
        node->span = advance().span;  // '['
        Bracketed inList(bracketDepth_);
        while (!at(TokenType::RBracket)) {
            node->elems.push_back(parseExpr());
            if (!at(TokenType::Comma)) break;
            advance();
        }
        expect(TokenType::RBracket, "']' to close the list");
        return node;
    }

    // `{}` and `{k: v, ...}` are Dicts; `{a, b, ...}` is a Set.
    ast::ExprPtr parseBraceLiteral() {
        SourceSpan span = advance().span;  // '{'
        Bracketed inBraces(bracketDepth_);
        if (at(TokenType::RBrace)) {
            advance();
            auto dict = std::make_unique<ast::DictLiteral>();
            dict->span = span;
            return dict;
        }
        auto first = parseExpr();
        if (at(TokenType::Colon)) {
            auto dict = std::make_unique<ast::DictLiteral>();
            dict->span = span;
            advance();
            dict->entries.emplace_back(std::move(first), parseExpr());
            while (at(TokenType::Comma)) {
                advance();
                if (at(TokenType::RBrace)) break;
                auto key = parseExpr();
                expect(TokenType::Colon, "':' in dict entry");
                dict->entries.emplace_back(std::move(key), parseExpr());
            }
            expect(TokenType::RBrace, "'}' to close the dict");
            return dict;
        }
        auto set = std::make_unique<ast::SetLiteral>();
        set->span = span;
        set->elems.push_back(std::move(first));
        while (at(TokenType::Comma)) {
            advance();
            if (at(TokenType::RBrace)) break;
            set->elems.push_back(parseExpr());
        }
        expect(TokenType::RBrace, "'}' to close the set");
        return set;
    }

    // Parse one embedded expression out of an f-string's {...}.
    ast::ExprPtr parseEmbedded(const std::string& rawCode, SourceSpan span) {
        // Trim surrounding whitespace: `f"{ x }"` is valid, and a leading space would otherwise make
        // the (indentation-sensitive) sub-lexer emit an INDENT and fail.
        std::size_t b = rawCode.find_first_not_of(" \t");
        std::size_t e = rawCode.find_last_not_of(" \t");
        std::string code = (b == std::string::npos) ? std::string() : rawCode.substr(b, e - b + 1);
        if (code.empty()) throw KiritoError("f-string '{...}' must contain a single expression", span);
        // `span` points at the char right after `{`; advance past the leading whitespace we just
        // trimmed so the seed lands on the expression's first char (only spaces/tabs — no newline).
        if (b != std::string::npos && b > 0) span.col += static_cast<uint32_t>(b);
        // The embedded expression is lexed/parsed by a sub Lexer+Parser SEEDED at the f-string token's
        // line/col, so every AST node it produces carries a span absolute to the source file (not line 1)
        // — runtime/resolver errors inside an f-string then report the real file location (A02-2). A parse
        // error therefore already points at the faulty token; only one without a position takes the field's.
        ast::Program prog;
        try {
            Lexer lex(code, span.line, span.col);
            auto tokens = lex.tokenize();
            Parser sub(std::move(tokens), lex.source(), span, exprDepth_ + 1);  // carry nesting so deep f-string nesting is bounded
            prog = sub.parseProgram();
        } catch (const KiritoError& err) {
            throw KiritoError(err.message(), err.span.line != 0 ? err.span : span);
        }
        if (prog.stmts.size() != 1)
            throw KiritoError("f-string '{...}' must contain a single expression", span);
        auto* es = dynamic_cast<ast::ExprStmt*>(prog.stmts[0].get());
        if (!es) throw KiritoError("f-string '{...}' must contain an expression", span);
        return std::move(es->expr);
    }

    ast::ExprPtr parseFString(const Token& t) {
        auto node = std::make_unique<ast::FStringExpr>();
        node->span = t.span;
        const std::string& raw = t.text;
        std::string lit;
        auto flush = [&] {
            if (!lit.empty()) {
                ast::FStringExpr::Part p;
                p.literal = lit;
                node->parts.push_back(std::move(p));
                lit.clear();
            }
        };
        for (std::size_t i = 0; i < raw.size();) {
            char c = raw[i];
            if (c == '{') {
                if (i + 1 < raw.size() && raw[i + 1] == '{') { lit += '{'; i += 2; continue; }
                flush();
                // Find the matching `}` that closes this `{`. The scan must be QUOTE-AWARE: a brace
                // inside an embedded string literal (`f"{d['}']}"`) is data, not structure — counting
                // it would truncate the expression. Track a string state (open-quote char + escape) so
                // braces/colons inside `'...'`/`"..."` are skipped.
                std::size_t depth = 1, j = i + 1;
                char quote = 0;
                bool esc = false;
                for (; j < raw.size(); ++j) {
                    char cj = raw[j];
                    if (quote) {
                        if (esc) esc = false;
                        else if (cj == '\\') esc = true;
                        else if (cj == quote) quote = 0;
                        continue;
                    }
                    if (cj == '\'' || cj == '"') quote = cj;
                    else if (cj == '{') ++depth;
                    else if (cj == '}' && --depth == 0) break;
                }
                if (j >= raw.size() || depth != 0) throw KiritoError("unmatched '{' in f-string", t.span);
                ast::FStringExpr::Part p;
                p.isExpr = true;
                std::string inner = raw.substr(i + 1, j - (i + 1));
                // Split off an optional `:format-spec` at bracket depth 0 (so a `:` inside a slice
                // `x[1:2]` or a dict `{1:2}` is not mistaken for a spec separator) — and, likewise
                // quote-aware, so a `:` inside a string literal (`f"{'a:b'}"`) is not a spec separator.
                int bd = 0;
                char sq = 0;
                bool sesc = false;
                for (std::size_t k = 0; k < inner.size(); ++k) {
                    char ch = inner[k];
                    if (sq) {
                        if (sesc) sesc = false;
                        else if (ch == '\\') sesc = true;
                        else if (ch == sq) sq = 0;
                        continue;
                    }
                    if (ch == '\'' || ch == '"') sq = ch;
                    else if (ch == '(' || ch == '[' || ch == '{') ++bd;
                    else if (ch == ')' || ch == ']' || ch == '}') --bd;
                    else if (ch == ':' && bd == 0) { p.spec = inner.substr(k + 1); inner.resize(k); break; }
                }
                // Seed the sub-parse at the placeholder's TRUE source location, not the f-string
                // token's start: skip the r/R/f/F prefix + the opening quote (1 or 3), then add the
                // `{`'s index `i` within the literal. `t.text` is the raw (un-decoded) inner content,
                // so `i` maps linearly to source bytes. Falls back to the token span when source_ is
                // empty (a nested sub-parse — e.g. an f-string inside a deserialized function). (A01-2)
                SourceSpan exprSpan = t.span;
                if (!source_.empty()) {
                    std::size_t base = byteOf(t.span);
                    while (base < source_.size() &&
                           (source_[base]=='r'||source_[base]=='R'||source_[base]=='f'||source_[base]=='F'))
                        ++base;
                    if (base + 2 < source_.size() && (source_[base]=='"'||source_[base]=='\'') &&
                        source_[base+1]==source_[base] && source_[base+2]==source_[base]) base += 3;  // triple quote
                    else if (base < source_.size()) base += 1;                                        // single quote
                    exprSpan = spanOfByte(base + i + 1);   // +1 skips the `{`
                }
                p.expr = parseEmbedded(inner, exprSpan);
                node->parts.push_back(std::move(p));
                i = j + 1;
            } else if (c == '}') {
                if (i + 1 < raw.size() && raw[i + 1] == '}') { lit += '}'; i += 2; continue; }
                throw KiritoError("single '}' in f-string", t.span);
            } else if (c == '\\' && !t.raw && i + 1 < raw.size()) {
                // Route through the SAME cooked-escape decoder the lexer uses (common.hpp), so an f-
                // string's `\xHH` emits the U+00HH code point (not a raw byte) and an unknown escape
                // throws a lex error — identical to a plain string. Previously these diverged
                // (f"\xff" != "\xff"; f"\q" silently became "q").
                std::string err;
                std::size_t consumed = decodeCookedEscape(raw, i, lit, err);
                if (consumed == 0) throw KiritoError(err, t.span);
                i += consumed;
            } else {
                lit += c;
                ++i;
            }
        }
        flush();
        return node;
    }

    // `-9223372036854775808`: the smallest Integer, whose magnitude 2**63 alone is out of range. Called after a unary
    // minus; folds it with a literal of exactly that magnitude into one constant, unless something binds tighter than
    // the minus (`**`, `.`, `[`, `(`), where the literal stands alone and is out of range.
    ast::ExprPtr negatedSmallestInteger(SourceSpan minus) {
        if (!at(TokenType::Integer) || literalMagnitude(peek().text) != std::optional<uint64_t>(kTwoTo63)) return nullptr;
        const TokenType after = peekAt(1).type;
        if (after == TokenType::StarStar || after == TokenType::Dot || after == TokenType::LBracket ||
            after == TokenType::LParen)
            return nullptr;
        advance();
        return literal(std::numeric_limits<int64_t>::min(), minus);
    }
    static constexpr uint64_t kTwoTo63 = uint64_t{1} << 63;

    // The exact value of an Integer literal's text (decimal, or a 0x / 0b / 0o prefix validated by the lexer), or
    // nullopt if it exceeds 2**63 — the largest magnitude a literal may have, and only after a minus.
    static std::optional<uint64_t> literalMagnitude(const std::string& s) {
        int base = 10;
        std::size_t i = 0;
        if (s.size() >= 2 && s[0] == '0') {
            char b = s[1];
            if (b == 'x' || b == 'X') { base = 16; i = 2; }
            else if (b == 'b' || b == 'B') { base = 2; i = 2; }
            else if (b == 'o' || b == 'O') { base = 8; i = 2; }
        }
        uint64_t v = 0;
        for (; i < s.size(); ++i) {
            char c = s[i];
            int d = (c >= '0' && c <= '9') ? c - '0'
                  : (c >= 'a' && c <= 'f') ? c - 'a' + 10
                  : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : 0;
            if (__builtin_mul_overflow(v, static_cast<uint64_t>(base), &v) ||
                __builtin_add_overflow(v, static_cast<uint64_t>(d), &v) || v > kTwoTo63)
                return std::nullopt;
        }
        return v;
    }
    // An Integer literal's value; one beyond 2**63-1 is a compile error (the smallest Integer is written with a minus,
    // see negatedSmallestInteger).
    static int64_t intLiteral(const Token& t) {
        const auto v = literalMagnitude(t.text);
        if (!v || *v > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
            throw KiritoError("integer literal " + t.text + " is out of the Integer range (largest 9223372036854775807)",
                              t.span);
        return static_cast<int64_t>(*v);
    }
    template <typename T>
    static ast::ExprPtr literal(T value, SourceSpan span) {
        auto node = std::make_unique<ast::LiteralExpr>();
        node->span = span;
        node->value = std::move(value);
        return node;
    }

    static ast::ExprPtr binary(ast::ExprPtr lhs, BinOp op, ast::ExprPtr rhs, SourceSpan span) {
        auto node = std::make_unique<ast::BinaryExpr>();
        node->span = span;
        node->op = op;
        node->lhs = std::move(lhs);
        node->rhs = std::move(rhs);
        return node;
    }

    static ast::ExprPtr logical(ast::ExprPtr lhs, bool isAnd, ast::ExprPtr rhs, SourceSpan span) {
        auto node = std::make_unique<ast::LogicalExpr>();
        node->span = span;
        node->isAnd = isAnd;
        node->lhs = std::move(lhs);
        node->rhs = std::move(rhs);
        return node;
    }

    std::vector<Token> toks_;

    // Source-capture support (empty when the parser was constructed without source): the verbatim
    // newline-normalized source plus the byte offset of each line start, so a token's absolute
    // (line, col) maps to a byte offset. col counts CHARACTERS (Lexer::stepPosition), so byteOf walks the line's
    // UTF-8 to the col-th character. Used to slice a Function/class construct's exact source text between the
    // byte offset of its first token and the token that follows it.
    std::string source_;
    SourceSpan origin_{1, 1, 0};   // the file position of source_[0]
    std::vector<std::size_t> lineStart_;
    void buildLineIndex() {
        lineStart_.push_back(0);
        for (std::size_t i = 0; i < source_.size(); ++i)
            if (source_[i] == '\n') lineStart_.push_back(i + 1);
    }
    std::size_t byteOf(const SourceSpan& s) const {
        if (lineStart_.empty() || s.line < origin_.line) return 0;
        const std::size_t li = s.line - origin_.line;
        if (li >= lineStart_.size()) return source_.size();
        const std::size_t firstCol = li == 0 ? origin_.col : 1;
        std::size_t off = lineStart_[li];
        for (std::size_t chars = s.col < firstCol ? 0 : s.col - firstCol; off < source_.size(); ++off) {
            if (!Lexer::isUtf8Continuation(source_[off]) && chars-- == 0) break;
        }
        return off;
    }
    // The reverse of byteOf: a byte offset in source_ -> its 1-based (line, col). Used to seed the
    // f-string sub-lexer at the TRUE source location of an embedded placeholder (A01-2) — accounting
    // for the prefix + opening quote + the `{`'s offset within the literal, which the token span alone
    // ignores (it only pointed at the literal's start, so any non-leading placeholder drifted).
    SourceSpan spanOfByte(std::size_t off) const {
        SourceSpan s;
        if (lineStart_.empty()) { s.line = 1; s.col = 1; return s; }
        if (off > source_.size()) off = source_.size();
        auto it = std::upper_bound(lineStart_.begin(), lineStart_.end(), off);
        std::size_t li = static_cast<std::size_t>(it - lineStart_.begin()) - 1;
        s.line = static_cast<uint32_t>(li) + origin_.line;
        s.col = li == 0 ? origin_.col : 1;
        for (std::size_t i = lineStart_[li]; i < off; ++i) Lexer::stepPosition(source_[i], s.line, s.col);
        return s;
    }
    // Byte offset just past the last content token consumed — the end of a construct whose first token
    // is `toks_[startTok]` and which has just been fully parsed. The trailing Newline/Indent/Dedent
    // structure tokens are skipped because they sit at, or past, any comments and blank lines that
    // follow the body: comments emit no token, so anchoring on the next real token would sweep them in.
    std::size_t contentEnd(std::size_t startTok) const {
        std::size_t i = pos_;
        while (i > startTok + 1 && isStructural(toks_[i - 1].type)) --i;
        const Token& last = toks_[i - 1];
        return byteOf(last.span) + last.span.length;
    }
    static bool isStructural(TokenType t) {
        return t == TokenType::Newline || t == TokenType::Indent || t == TokenType::Dedent ||
               t == TokenType::EndOfFile;
    }

    // The verbatim source of the just-parsed construct whose first token is `toks_[startTok]`, right-
    // trimmed of trailing whitespace. Empty when no source was supplied — which makes a Function defined
    // there unserializable.
    std::string captureSource(std::size_t startTok) const {
        if (source_.empty()) return {};
        std::size_t a = byteOf(toks_[startTok].span);
        std::size_t b = std::min(contentEnd(startTok), source_.size());
        if (b <= a) return {};
        std::string text = source_.substr(a, b - a);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t' ||
                                 text.back() == '\n' || text.back() == '\r'))
            text.pop_back();
        return text;
    }

    size_t pos_ = 0;
    bool blockJustClosed_ = false;
    int loopDepth_ = 0;   // > 0 inside a while/for body (for break/continue validity)
    int funcDepth_ = 0;   // > 0 inside a function body (for return validity)
    // > 0 inside ( ), [ ] or { }: there a comma after an inline function body belongs to the brackets (the
    // next argument or element), so an inline `assert` takes no message.
    int bracketDepth_ = 0;
    struct Bracketed {
        int& d;
        explicit Bracketed(int& depth) : d(depth) { ++d; }
        ~Bracketed() { --d; }
        Bracketed(const Bracketed&) = delete;
        Bracketed& operator=(const Bracketed&) = delete;
    };
    int exprDepth_ = 0;   // current expression nesting (bounded by DepthGuard, anti-stack-overflow)
};

}  // namespace kirito

#endif
