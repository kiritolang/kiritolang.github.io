#ifndef KIRITO_ANALYZER_HPP
#define KIRITO_ANALYZER_HPP

// Static analysis (lint) pass over the AST. Runs once after parsing, before execution, and reports
// non-fatal warnings to be printed to stderr by the caller. It is deliberately SOUND-leaning: it
// only warns when confident, to avoid false positives.
//
// Rules:
//   - a `var` declaration whose name is never read in its scope (or an enclosing closure) ->
//     "variable 'x' is assigned but never used".
//   - a bare expression statement whose value is non-None and has no useful side effect (a name,
//     literal, arithmetic, comparison, indexing, collection literal, f-string, or a call to a
//     locally-defined function that always returns a value) -> "result of expression is unused;
//     prefix with 'discard' to ignore it intentionally". `discard EXPR` suppresses this.
//   - a second `var` of the same name in one block -> "re-declared in this block" (block-scoped to
//     avoid flagging the legitimate `if: var x .. else: var x` pattern).
//   - a `var` in a NESTED block whose name is already bound in an ENCLOSING block of the SAME scope
//     -> "shadows an outer 'x'". The enclosing binding can be a `var`, a parameter, a `for` loop
//     variable, or a `catch`/`with ... as` name — every one of these lives in the shared scope.
//     Because if/while/for/with/try blocks share their enclosing function/module scope (see
//     resolver.hpp), such a `var` silently REBINDS the outer binding instead of introducing a new
//     local — a footgun for anyone expecting block scoping. Only same-scope ancestor shadowing is
//     flagged: sibling branches (if/else) and shadowing an ENCLOSING function's/module's variable
//     (a different, legitimate scope) stay silent.
//   - a statement that can never run because the block already returned/threw/broke/continued ->
//     "unreachable code".
//   - `x = x` -> "self-assignment ... has no effect".
//   - reading a variable before its declaration in the same scope -> "variable 'x' is read before it is
//     declared". Only when that read must fail: every declaration comes later, and no loop around the
//     read contains one (a later pass could be fine).
//   - a call to a builtin whose arguments cannot bind -> the interpreter's own message for that call.
//   - a function annotated to return a value whose body can run off its end -> "... can end without
//     returning a value". Only for ends that are plainly reachable; see runsOffEnd.
//   - dividing a number literal by a literal zero -> "this division always fails".
// (A repeated parameter name is a hard PARSE error now — see parser.hpp — not an analyzer warning.)

#include <algorithm>
#include <bit>
#include <cstdint>
#include <functional>
#include <string>
#include <variant>
#include <vector>

#include "fum/unordered_map.hpp"
#include "fum/unordered_set.hpp"
#include "ast.hpp"
#include "common.hpp"
#include "locals.hpp"
#include "vm.hpp"

namespace kirito {

struct Warning {
    SourceSpan span;
    std::string message;
};

// Why a call to builtin `name` with this many positional arguments and these keywords must fail, or "" if
// it binds (or `name` is not a builtin with a declared signature).
using CallCheck = std::function<std::string(const std::string& name, std::size_t positional,
                                            const std::vector<std::string>& keywords)>;

// The check for a VM's actual builtins: it runs their real argument binder, so the analyzer can never
// disagree with the interpreter about a signature or its message. The VM must outlive the result.
inline CallCheck builtinCallCheck(KiritoVM& vm) {
    return [&vm](const std::string& name, std::size_t positional, const std::vector<std::string>& keywords) {
        const auto& globals = static_cast<const EnvValue&>(vm.arena().deref(vm.global()));
        for (const auto& [known, handle] : globals.locals()) {
            if (known != name) continue;
            const auto* fn = dynamic_cast<const NativeFunction*>(&vm.arena().deref(handle));
            if (!fn || !fn->hasSignature()) break;
            std::vector<NamedArg> named;
            for (const auto& k : keywords) named.push_back({k, Handle{}});
            try { fn->bindArgs(std::vector<Handle>(positional), named); }
            catch (const KiritoError& e) { return e.message(); }
            break;
        }
        return std::string();
    };
}

class Analyzer {
public:
    // Without a check, calls to builtins are not examined.
    explicit Analyzer(CallCheck builtinCall = {}) : builtinCall_(std::move(builtinCall)) {}

    std::vector<Warning> analyze(const ast::Program& program) {
        // The module scope. Module-level names are exports (a .ki file's public API), so we never
        // flag them as unused — only function-local variables are checked. Functions push their own
        // (checked) scopes onto scopes_.
        pushScope(/*checkUnused=*/false);
        collectBlockDecls(program.stmts, scopes_.back().allDecls);
        for (const auto& s : program.stmts) collectFunctions(*s);  // pre-pass: name -> function
        analyzeBlock(program.stmts);
        popScope();
        return std::move(warnings_);
    }

private:
    // Per-scope record of declared names: span of declaration + whether it has been read + whether
    // it is a parameter (parameters are never warned about — unused params are idiomatic).
    struct Decl { SourceSpan span; bool used = false; bool isParam = false; };
    struct Scope {
        fum::unordered_map<std::string, Decl> decls;
        fum::unordered_map<std::string, const ast::FunctionExpr*> funcs;
        NameSet allDecls;                 // every name this scope declares anywhere, seen yet or not
        std::vector<NameSet> loopDecls;   // per enclosing loop: the names declared in it
        NameSet earlyReported;            // names already reported as read too early
        bool checkUnused = true;  // false for module/class scopes (their names are exports/members)
        bool isClass = false;     // a class body resolves names through the enclosing scopes as well
    };
    CallCheck builtinCall_;
    std::vector<Scope> scopes_;
    std::vector<Warning> warnings_;
    // The chain of names BOUND in each block on the path from the current scope's outermost block
    // down to the block being analyzed (index 0 = outermost). A block's entry holds its `var`
    // declarations plus the bindings a `for`/`catch`/`with` introduces for its body (modelled as a
    // synthetic ancestor block, like a function's parameters). A `var` whose name appears in an
    // ANCESTOR entry silently rebinds it (blocks share the enclosing scope) — the shadowing footgun.
    // Reset per scope (saved/restored by push/popScope), because shadowing a name from an ENCLOSING
    // function/module is a distinct, legitimate scope and must NOT be flagged.
    std::vector<fum::unordered_set<std::string>> blockChain_;
    std::vector<std::vector<fum::unordered_set<std::string>>> savedChains_;
    fum::unordered_set<std::string> pendingUsed_;  // names read before their declaration (forward capture)
    int depth_ = 0;  // analyzeExpr recursion depth (bounded, anti-stack-overflow)
    struct DepthPop { int& d; ~DepthPop() { --d; } };

    void pushScope(bool checkUnused = true) {
        scopes_.emplace_back(); scopes_.back().checkUnused = checkUnused;
        // A scope boundary resets the block chain — shadowing is only a footgun WITHIN one scope
        // (blocks sharing it); shadowing an enclosing scope's name is legitimate lexical shadowing.
        savedChains_.push_back(std::move(blockChain_));
        blockChain_.clear();
    }
    void popScope() {
        Scope& sc = scopes_.back();
        if (sc.checkUnused)
            for (auto& [name, d] : sc.decls)
                if (!d.used && !d.isParam && name != "self" && name[0] != '_')
                    warnings_.push_back({d.span, "variable '" + name + "' is assigned but never used"});
        scopes_.pop_back();
        blockChain_ = std::move(savedChains_.back());
        savedChains_.pop_back();
    }

    // True if `name` was bound (as a `var`, parameter, `for` variable, or `catch`/`with` name) in an
    // ANCESTOR block of the block currently being analyzed, within this same scope — i.e. a `var name`
    // here rebinds it.
    bool shadowsEnclosingBlock(const std::string& name) const {
        if (blockChain_.empty()) return false;
        for (std::size_t i = 0; i + 1 < blockChain_.size(); ++i)
            if (blockChain_[i].count(name)) return true;
        return false;
    }

    // True if `name` is already bound in any live scope (current or enclosing). Used to distinguish a
    // genuine first `var x = x` (reads the unassigned new binding -> runtime failure) from a
    // re-declaration `var x = 5; var x = x` (reads the prior value -> valid, must not be flagged).
    bool isBound(const std::string& name) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it)
            if (it->decls.count(name)) return true;
        return false;
    }

    // True if `name` is declared, now or further down, in any scope visible here: then it is not a builtin.
    bool isUserName(const std::string& name) const {
        for (const Scope& s : scopes_)
            if (s.decls.count(name) || s.allDecls.count(name)) return true;
        return false;
    }

    void warnIfReadTooEarly(const std::string& name, SourceSpan span) {
        Scope& s = scopes_.back();
        if (s.isClass || s.decls.count(name) || !s.allDecls.count(name)) return;
        for (const NameSet& loop : s.loopDecls) if (loop.count(name)) return;
        if (s.earlyReported.insert(name).second)
            warnings_.push_back({span, "variable '" + name + "' is read before it is declared"});
    }

    // Analyze a loop body, and the condition evaluated before each round, remembering what the body declares:
    // a read inside the loop may follow a declaration that stands below it.
    void analyzeLoop(const ast::Expr* cond, const ast::Block& body) {
        NameSet declared;
        collectBlockDecls(body, declared);
        const std::size_t scope = scopes_.size() - 1;   // nested functions may reallocate scopes_
        scopes_[scope].loopDecls.push_back(std::move(declared));
        if (cond) analyzeExpr(*cond);
        analyzeBlock(body);
        scopes_[scope].loopDecls.pop_back();
    }

    // Can control plainly reach the end of `block`? Says no when unsure: a condition chain or a loop may be
    // exhaustive in ways only its author knows, and a trailing call may never return (sys.exit).
    static bool runsOffEnd(const ast::Block& block) {
        if (block.empty() || hasTerminator(block)) return false;
        const ast::Stmt& last = *block.back();
        if (const auto* i = dynamic_cast<const ast::IfStmt*>(&last)) {
            if (!i->orelse && i->branches.size() > 1) return false;
            if (!i->orelse) return true;
            for (const auto& [cond, body] : i->branches) if (runsOffEnd(body)) return true;
            return runsOffEnd(*i->orelse);
        }
        if (const auto* t = dynamic_cast<const ast::TryStmt*>(&last)) {
            if (t->hasFinally && hasTerminator(t->finallyBody)) return false;
            if (runsOffEnd(t->body)) return true;
            for (const auto& h : t->handlers) if (runsOffEnd(h.body)) return true;
            return false;
        }
        if (const auto* w = dynamic_cast<const ast::WithStmt*>(&last)) return runsOffEnd(w->body);
        return dynamic_cast<const ast::VarDeclStmt*>(&last) || dynamic_cast<const ast::AssignStmt*>(&last);
    }
    static bool hasTerminator(const ast::Block& block) {
        return std::any_of(block.begin(), block.end(), [](const auto& s) { return isTerminator(*s); });
    }

    static bool isNumber(const ast::Expr& e, bool mustBeZero) {
        if (const auto* u = dynamic_cast<const ast::UnaryExpr*>(&e))
            return u->op == UnOp::Neg && isNumber(*u->operand, mustBeZero);
        const auto* lit = dynamic_cast<const ast::LiteralExpr*>(&e);
        if (!lit) return false;
        if (const auto* i = std::get_if<int64_t>(&lit->value)) return !mustBeZero || *i == 0;
        if (const auto* d = std::get_if<double>(&lit->value)) return !mustBeZero || *d == 0.0;
        return false;
    }

    void declare(const std::string& name, SourceSpan span, bool isParam = false) {
        // A name read BEFORE its declaration in source order — a local captured by an EARLIER-defined
        // nested function, or mutual recursion (`isEven` referencing `isOdd` declared below) — calls
        // markUsed() before this declare(), so the mark would be lost and the local spuriously flagged
        // "assigned but never used" (F02-1). The resolver resolves such forward references by MEMBERSHIP;
        // mirror that here: if the name was used-before-declared, the new binding starts already used.
        bool wasForwardUsed = pendingUsed_.erase(name) > 0;
        scopes_.back().decls[name] = Decl{span, wasForwardUsed, isParam};
    }
    void markUsed(const std::string& name) {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto f = it->decls.find(name);
            if (f != it->decls.end()) { f->second.used = true; return; }
        }
        // Not yet declared in any live scope — remember it so a later declare() in this analysis marks
        // it used (forward capture / mutual recursion). A name that stays pending is a builtin/free
        // variable the resolver validates separately; leaving it here is harmless (worst case a later
        // same-named local is conservatively not warned — never a false POSITIVE).
        pendingUsed_.insert(name);
    }
    const ast::FunctionExpr* lookupFunc(const std::string& name) {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto f = it->funcs.find(name);
            if (f != it->funcs.end()) return f->second;
            if (it->decls.count(name) || it->allDecls.count(name)) return nullptr;   // hides an outer function
        }
        return nullptr;
    }

    // Pre-pass within a scope: record `var f = Function(...)` bindings so a forward/recursive call
    // can be recognized. Only direct function-literal initializers are tracked.
    void collectFunctions(const ast::Stmt& s) {
        if (const auto* v = dynamic_cast<const ast::VarDeclStmt*>(&s)) {
            if (v->names.size() == 1 && v->init)
                if (const auto* fn = dynamic_cast<const ast::FunctionExpr*>(v->init.get()))
                    scopes_.back().funcs[v->names[0]] = fn;
        }
    }

    // Does this function always end a value-producing return on every path? Conservative: true if
    // its return annotation has any non-None member (a `-> None` — or a union of only `None` — yields
    // nothing), OR the final statement is `return <expr>`.
    static bool alwaysReturnsValue(const ast::FunctionExpr& fn) {
        if (!fn.returnAnnotation.empty()) {
            for (const auto& t : fn.returnAnnotation) if (t != "None") return true;
            return false;
        }
        if (fn.body.empty()) return false;
        const auto* ret = dynamic_cast<const ast::ReturnStmt*>(fn.body.back().get());
        return ret && ret->value != nullptr;
    }

    // A statement that unconditionally transfers control, so anything after it in the same block is
    // unreachable. (Conservative: an `if` that returns on every branch is NOT treated as one — that
    // would need flow analysis and risk false positives.)
    static bool isTerminator(const ast::Stmt& s) {
        return dynamic_cast<const ast::ReturnStmt*>(&s) || dynamic_cast<const ast::ThrowStmt*>(&s)
            || dynamic_cast<const ast::BreakStmt*>(&s) || dynamic_cast<const ast::ContinueStmt*>(&s);
    }

    // --- statement walk -------------------------------------------------------------------------
    void analyzeBlock(const ast::Block& block) {
        blockChain_.emplace_back();                 // this block's `var`/param name set
        const std::size_t level = blockChain_.size() - 1;   // index (stable across nested reallocs)
        bool terminated = false, unreachableWarned = false;
        for (const auto& s : block) {
            if (terminated && !unreachableWarned) {
                warnings_.push_back({s->span, "unreachable code (the block already returns/throws/"
                                              "breaks/continues before this)"});
                unreachableWarned = true;  // one warning per block is enough
            }
            if (const auto* v = dynamic_cast<const ast::VarDeclStmt*>(s.get()))
                for (const auto& name : v->names) {
                    if (!blockChain_[level].insert(name).second)
                        warnings_.push_back({v->span,
                            "variable '" + name + "' is re-declared in this block"});
                    else if (shadowsEnclosingBlock(name))
                        warnings_.push_back({v->span, "variable '" + name + "' shadows an outer '" +
                            name + "'; nested blocks share the enclosing scope, so this `var` rebinds "
                            "it rather than declaring a new variable (use `=` to rebind, or rename)"});
                }
            analyzeStmt(*s);
            if (isTerminator(*s)) terminated = true;
        }
        blockChain_.pop_back();
    }

    void analyzeStmt(const ast::Stmt& s) {
        if (const auto* e = dynamic_cast<const ast::ExprStmt*>(&s)) {
            warnIfUnusedResult(*e->expr);
            analyzeExpr(*e->expr);
        } else if (const auto* d = dynamic_cast<const ast::DiscardStmt*>(&s)) {
            analyzeExpr(*d->expr);  // discard explicitly accepts an ignored value
        } else if (const auto* v = dynamic_cast<const ast::VarDeclStmt*>(&s)) {
            // `var x = x` reads the not-yet-assigned NEW binding (the declaration shadows by membership),
            // so it fails at runtime — UNLESS `x` is already bound in a live scope, in which case this is
            // a re-declaration whose initializer reads the prior value (valid). Only flag the genuine
            // first-binding case, so `var x = 5; var x = x` is not a false positive.
            if (const auto* initName = dynamic_cast<const ast::NameExpr*>(v->init.get()))
                if (!isBound(initName->name))
                    for (const auto& name : v->names)
                        if (name == initName->name) {
                            warnings_.push_back({v->span, "variable '" + name +
                                "' is used in its own initializer (reads the unassigned new binding)"});
                            scopes_.back().earlyReported.insert(name);   // this says it better
                            break;
                        }
            analyzeExpr(*v->init);
            for (const auto& name : v->names) declare(name, v->span);
        } else if (const auto* a = dynamic_cast<const ast::AssignStmt*>(&s)) {
            // `x = x` is a no-op (the simple name-to-name case; member/index can have side effects
            // through custom protocols, so they are left alone).
            const auto* tgtName = dynamic_cast<const ast::NameExpr*>(a->target.get());
            const auto* valName = dynamic_cast<const ast::NameExpr*>(a->value.get());
            if (tgtName && valName && tgtName->name == valName->name)
                warnings_.push_back({a->span, "self-assignment of '" + tgtName->name + "' has no effect"});
            analyzeExpr(*a->value);
            analyzeAssignTarget(*a->target);
        } else if (const auto* i = dynamic_cast<const ast::IfStmt*>(&s)) {
            for (const auto& [cond, body] : i->branches) { analyzeExpr(*cond); analyzeBlock(body); }
            if (i->orelse) analyzeBlock(*i->orelse);
        } else if (const auto* w = dynamic_cast<const ast::WhileStmt*>(&s)) {
            analyzeLoop(w->cond.get(), w->body);
        } else if (const auto* f = dynamic_cast<const ast::ForStmt*>(&s)) {
            analyzeExpr(*f->iterable);
            for (const auto& name : f->vars) declare(name, f->span);  // loop vars count as used-ish
            for (const auto& name : f->vars) markUsed(name);          // don't warn on loop variables
            // The loop variables live in the shared scope (they persist past the loop), so a `var` of
            // the same name in the body silently rebinds them — model them as a synthetic ancestor
            // block of the body (like a function's parameters) so that shadow is flagged.
            blockChain_.emplace_back();
            for (const auto& name : f->vars) blockChain_.back().insert(name);
            analyzeLoop(nullptr, f->body);
            blockChain_.pop_back();
        } else if (const auto* r = dynamic_cast<const ast::ReturnStmt*>(&s)) {
            if (r->value) analyzeExpr(*r->value);
        } else if (const auto* t = dynamic_cast<const ast::TryStmt*>(&s)) {
            analyzeBlock(t->body);
            for (const auto& h : t->handlers) {
                if (h.type) analyzeExpr(*h.type);
                if (!h.name.empty()) { declare(h.name, t->span); markUsed(h.name); }
                // The `catch ... as name` binding shares the enclosing scope; model it as a synthetic
                // ancestor block so a `var name` inside the handler is flagged as a silent rebind.
                blockChain_.emplace_back();
                if (!h.name.empty()) blockChain_.back().insert(h.name);
                analyzeBlock(h.body);
                blockChain_.pop_back();
            }
            if (t->hasFinally) analyzeBlock(t->finallyBody);
        } else if (const auto* th = dynamic_cast<const ast::ThrowStmt*>(&s)) {
            analyzeExpr(*th->value);
        } else if (const auto* c = dynamic_cast<const ast::ClassStmt*>(&s)) {
            if (c->base) analyzeExpr(*c->base);
            declare(c->name, c->span); markUsed(c->name);  // a class name is a definition, not noise
            pushScope(/*checkUnused=*/false);  // class members are methods/attrs, never "unused"
            scopes_.back().isClass = true;
            collectBlockDecls(c->body, scopes_.back().allDecls);
            for (const auto& m : c->body) collectFunctions(*m);
            analyzeBlock(c->body);
            popScope();
        } else if (const auto* wi = dynamic_cast<const ast::WithStmt*>(&s)) {
            analyzeExpr(*wi->context);
            if (!wi->name.empty()) { declare(wi->name, wi->span); markUsed(wi->name); }
            // The `with ... as name` binding shares the enclosing scope; model it as a synthetic
            // ancestor block so a `var name` inside the body is flagged as a silent rebind.
            blockChain_.emplace_back();
            if (!wi->name.empty()) blockChain_.back().insert(wi->name);
            analyzeBlock(wi->body);
            blockChain_.pop_back();
        } else if (const auto* td = dynamic_cast<const ast::TodoStmt*>(&s)) {
            warnings_.push_back({td->span, td->message.empty()
                                               ? "todo: not yet implemented"
                                               : "todo: " + td->message});
        } else if (const auto* as = dynamic_cast<const ast::AssertStmt*>(&s)) {
            analyzeExpr(*as->cond);
            if (as->message) analyzeExpr(*as->message);
        } else if (const auto* sw = dynamic_cast<const ast::SwitchStmt*>(&s)) {
            analyzeExpr(*sw->subject);
            for (const auto& cl : sw->cases) {
                for (const auto& cv : cl.values) analyzeExpr(*cv);
                analyzeBlock(cl.body);
            }
            if (sw->hasDefault) analyzeBlock(sw->defaultBody);
        }
        // Break/Continue/Pass have nothing to analyze.
    }

    // An assignment target reads any names used to compute the location (index/member objects), and
    // for a bare name records nothing (it is a write, not a use).
    void analyzeAssignTarget(const ast::Expr& target) {
        ast::walkAssignTarget(target,
            [](const ast::NameExpr&) {},                   // a bare-name target is a write, not a use
            [&](const ast::Expr& e) { analyzeExpr(e); });  // index/member objects + keys are read
    }

    // --- "unused result" rule -------------------------------------------------------------------
    void warnIfUnusedResult(const ast::Expr& e) {
        if (producesUnusedValue(e))
            warnings_.push_back({e.span,
                "result of expression is unused; prefix with 'discard' to ignore it intentionally"});
    }

    // True when using `e` as a bare statement discards a value that the author very likely meant to
    // use, AND `e` has no side effect worth keeping. Calls are only flagged when we can see the
    // callee is a local function that always returns a value (native/unknown calls are left alone).
    bool producesUnusedValue(const ast::Expr& e) {
        switch (e.exprKind()) {
            case ast::ExprKind::Name:
            case ast::ExprKind::Index:
            case ast::ExprKind::Member:
            case ast::ExprKind::Tuple: {
                return true;
            } break;
            default: { } break;
        }
        if (const auto* lit = dynamic_cast<const ast::LiteralExpr*>(&e))
            return !std::holds_alternative<std::monostate>(lit->value);  // None literal is fine
        if (dynamic_cast<const ast::BinaryExpr*>(&e)) return true;
        if (dynamic_cast<const ast::UnaryExpr*>(&e)) return true;
        if (dynamic_cast<const ast::LogicalExpr*>(&e)) return true;
        if (dynamic_cast<const ast::ConditionalExpr*>(&e)) return true;
        if (dynamic_cast<const ast::ListLiteral*>(&e)) return true;
        if (dynamic_cast<const ast::SetLiteral*>(&e)) return true;
        if (dynamic_cast<const ast::DictLiteral*>(&e)) return true;
        if (dynamic_cast<const ast::FStringExpr*>(&e)) return true;
        if (const auto* call = dynamic_cast<const ast::CallExpr*>(&e)) {
            if (const auto* n = dynamic_cast<const ast::NameExpr*>(call->callee.get()))
                if (const ast::FunctionExpr* fn = lookupFunc(n->name))
                    return alwaysReturnsValue(*fn);
        }
        return false;
    }

    // --- expression walk (use-tracking + nested functions) --------------------------------------
    // A per-type comparison key for a constant literal dict key (empty for None / non-scalar). Keys
    // are exact per type, so only same-type-same-value duplicates are flagged (never a false positive;
    // cross-type numeric equivalences like 1 vs 1.0 are conservatively left unflagged). Doubles key on
    // their exact BIT pattern — std::to_string(double) prints only 6 fractional digits, so two distinct
    // literals agreeing to 6 places (e.g. 1.0000001 / 1.0000002) would otherwise collide and be flagged
    // as a spurious "duplicate". NaN keys are never flagged: nan != nan, so a repeated NaN literal is not
    // an overwrite (both entries survive at run time).
    template <class V>
    static std::string constLiteralKey(const V& v) {
        if (std::holds_alternative<bool>(v)) return std::get<bool>(v) ? "B1" : "B0";
        if (std::holds_alternative<int64_t>(v)) return "I" + std::to_string(std::get<int64_t>(v));
        if (std::holds_alternative<double>(v)) {
            double d = std::get<double>(v);
            if (d != d) return std::string();                       // NaN never collides (nan != nan)
            std::uint64_t bits = std::bit_cast<std::uint64_t>(d == 0.0 ? 0.0 : d);  // -0.0 == 0.0 as keys
            return "F" + std::to_string(bits);
        }
        if (std::holds_alternative<std::string>(v)) return "S" + std::get<std::string>(v);
        return std::string();
    }

    void analyzeExpr(const ast::Expr& e) {
        // Bound recursion so a pathologically deep AST can't overflow the stack during analysis.
        // The analyzer is best-effort (non-fatal lint), so on an over-deep tree we simply stop
        // descending rather than throw — execution's own guards will report the real problem.
        if (depth_ > 2500) return;
        ++depth_;
        DepthPop pop{depth_};
        if (const auto* n = dynamic_cast<const ast::NameExpr*>(&e)) {
            markUsed(n->name);
            warnIfReadTooEarly(n->name, n->span);
        } else if (const auto* u = dynamic_cast<const ast::UnaryExpr*>(&e)) {
            analyzeExpr(*u->operand);
        } else if (const auto* b = dynamic_cast<const ast::BinaryExpr*>(&e)) {
            analyzeExpr(*b->lhs); analyzeExpr(*b->rhs);
            if ((b->op == BinOp::Div || b->op == BinOp::FloorDiv || b->op == BinOp::Mod) &&
                isNumber(*b->lhs, false) && isNumber(*b->rhs, true))
                warnings_.push_back({b->span, "this division always fails (the divisor is zero)"});
        } else if (const auto* l = dynamic_cast<const ast::LogicalExpr*>(&e)) {
            analyzeExpr(*l->lhs); analyzeExpr(*l->rhs);
        } else if (const auto* cnd = dynamic_cast<const ast::ConditionalExpr*>(&e)) {
            analyzeExpr(*cnd->cond); analyzeExpr(*cnd->then); analyzeExpr(*cnd->orelse);
        } else if (const auto* c = dynamic_cast<const ast::CallExpr*>(&e)) {
            analyzeExpr(*c->callee);
            std::vector<std::string> seenKw;   // duplicate keyword arg at a call site is always a mistake
            for (const auto& a : c->args) {
                analyzeExpr(*a.value);
                if (!a.name.empty()) {
                    if (std::find(seenKw.begin(), seenKw.end(), a.name) != seenKw.end())
                        warnings_.push_back({e.span, "duplicate keyword argument '" + a.name + "' in call"});
                    else seenKw.push_back(a.name);
                }
            }
            const auto* callee = dynamic_cast<const ast::NameExpr*>(c->callee.get());
            if (callee && builtinCall_ && !isUserName(callee->name)) {
                std::size_t positional = 0;
                for (const auto& a : c->args) if (a.name.empty()) ++positional;
                const std::string problem = builtinCall_(callee->name, positional, seenKw);
                if (!problem.empty()) warnings_.push_back({e.span, "this call always fails: " + problem});
            }
        } else if (const auto* m = dynamic_cast<const ast::MemberExpr*>(&e)) {
            analyzeExpr(*m->object);
        } else if (const auto* ix = dynamic_cast<const ast::IndexExpr*>(&e)) {
            analyzeExpr(*ix->object);
            for (const auto& k : ix->indices) analyzeExpr(*k);
        } else if (const auto* sl = dynamic_cast<const ast::SliceExpr*>(&e)) {
            if (sl->object) analyzeExpr(*sl->object);   // null object = a slice LITERAL (multi-axis key)
            if (sl->start) analyzeExpr(*sl->start);
            if (sl->stop) analyzeExpr(*sl->stop);
            if (sl->step) analyzeExpr(*sl->step);
        } else if (const auto* lst = dynamic_cast<const ast::ListLiteral*>(&e)) {
            for (const auto& x : lst->elems) analyzeExpr(*x);
        } else if (const auto* st = dynamic_cast<const ast::SetLiteral*>(&e)) {
            for (const auto& x : st->elems) analyzeExpr(*x);
        } else if (const auto* dt = dynamic_cast<const ast::DictLiteral*>(&e)) {
            NameSet seenKeys;   // duplicate CONSTANT keys silently collapse (last wins)
            for (const auto& [k, v] : dt->entries) {
                analyzeExpr(*k); analyzeExpr(*v);
                if (const auto* lit = dynamic_cast<const ast::LiteralExpr*>(k.get())) {
                    std::string key = constLiteralKey(lit->value);
                    if (!key.empty() && !seenKeys.insert(key).second)
                        warnings_.push_back({k->span, "duplicate key in dict literal (an earlier entry is overwritten)"});
                }
            }
        } else if (const auto* fs = dynamic_cast<const ast::FStringExpr*>(&e)) {
            for (const auto& p : fs->parts) if (p.isExpr) analyzeExpr(*p.expr);
        } else if (const auto* tup = dynamic_cast<const ast::TupleExpr*>(&e)) {
            for (const auto& x : tup->elems) analyzeExpr(*x);
        } else if (const auto* star = dynamic_cast<const ast::StarExpr*>(&e)) {
            analyzeExpr(*star->inner);
        } else if (const auto* fn = dynamic_cast<const ast::FunctionExpr*>(&e)) {
            analyzeFunction(*fn);
        }
        // LiteralExpr: nothing to do.
    }

    void analyzeFunction(const ast::FunctionExpr& fn) {
        pushScope();
        // Parameters form the body's outermost ancestor block: a `var p` in the body (or a nested
        // block) reusing a parameter name silently rebinds the parameter, so flag it like any shadow.
        // (Duplicate parameter names are a hard PARSE error — parser.hpp — so the AST never holds one.)
        blockChain_.emplace_back();
        for (const auto& p : fn.params) {
            if (p.defaultValue) analyzeExpr(*p.defaultValue);  // defaults evaluate in the outer-ish scope
            declare(p.name, fn.span, /*isParam=*/true);
            blockChain_.back().insert(p.name);
        }
        collectBlockDecls(fn.body, scopes_.back().allDecls);   // after the defaults, which cannot see the body
        for (const auto& s : fn.body) collectFunctions(*s);
        analyzeBlock(fn.body);
        const auto& returns = fn.returnAnnotation;
        if (!returns.empty() && std::find(returns.begin(), returns.end(), "None") == returns.end() && runsOffEnd(fn.body))
            warnings_.push_back({fn.span, "a function annotated to return a value can end without returning one"});
        blockChain_.pop_back();
        popScope();
    }
};

// Convenience: analyze a parsed program and return formatted "line:col: warning: msg" strings.
inline std::vector<std::string> formatWarnings(const std::vector<Warning>& warnings,
                                               const std::string& file) {
    std::vector<std::string> out;
    for (const auto& w : warnings)
        out.push_back(file + ":" + std::to_string(w.span.line) + ":" + std::to_string(w.span.col) +
                      ": warning: " + w.message);
    return out;
}

}  // namespace kirito

#endif
