#ifndef KIRITO_COMPILER_HPP
#define KIRITO_COMPILER_HPP

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "fum/unordered_map.hpp"
#include "fum/unordered_set.hpp"
#include "ast.hpp"
#include "bytecode.hpp"
#include "builtins.hpp"   // the core value types (Int/Float/Str/…) the emitted constants use
#include "locals.hpp"     // collectBlockDecls + capturedLocals for slot-addressed locals
#include "vm.hpp"

namespace kirito {

// Compile a body once, caching the Proto on the VM. Defined below; forward-declared so the compiler
// can eagerly compile a nested class body (a genuine error there propagates as a KiritoError).
inline const Proto* protoForBody(KiritoVM& vm, const ast::Block& body, bool isFunction,
                                 const ast::FunctionExpr* fnDef = nullptr);

// Runtime operator + switch-key helpers (defined later, in runtime.hpp — included by the umbrella AFTER
// compiler.hpp). Forward-declared here so the compiler can CONSTANT-FOLD a `switch` case label through
// the exact same semantics the VM uses at run time (so `case 3 + 4` keys identically to a runtime `3+4`).
inline Handle applyUnaryOp(KiritoVM& vm, UnOp op, Handle operand);
inline Handle applyBinaryOp(KiritoVM& vm, BinOp op, Handle lhs, Handle rhs);
inline std::optional<std::string> scalarSwitchKey(KiritoVM& vm, Handle h);
inline FormatSpec parseFormatSpec(const std::string& spec);  // pre-parse constant f-string specs

// Compiles a Block (a function body, the top-level program, or a class body) into a Proto — the AST's
// second visitor, alongside the parser. It emits stack-machine instructions that reuse the runtime's
// value/operator/call semantics verbatim. It handles every AST node; a genuine program error (a deep
// nest, an invalid assignment target, positional-after-keyword) is thrown as a KiritoError.
class Compiler : public ast::ExprVisitor, public ast::StmtVisitor {
public:
    Compiler(KiritoVM& vm, Proto& proto) : vm_(vm), proto_(proto) {}

    // Compile a whole body. isFunction picks the implicit tail: a function falls off the end
    // returning None; the top-level program returns its last expression value (the REPL echo).
    void compile(const ast::Block& body, bool isFunction, const ast::FunctionExpr* fnDef = nullptr) {
        classScope_ = (isFunction && !fnDef);             // a class body: isFunction with no FunctionExpr def
        if (fnDef) assignLocalSlots(*fnDef, body);        // a function: slot-address its non-captured locals
        else if (isFunction) collectClassEnvSlots(body);  // a class body (isFunction, no fnDef): index its names
        constMutable_ = kirito::mutatedOrRedeclared(body);  // names a `var f = fn` must NOT be, to be inlinable
        compileBlock(body);
        if (isFunction) { emit(Op::LoadNone); emit(Op::Return); }
        else { emit(Op::LoadResult); emit(Op::Return); }
        proto_.localCount = nextSlot_;  // includes $with hidden slots allocated during compilation
    }

    // Compile a single expression to a self-contained Proto (push the value, return it) — for a
    // parameter's default value, which is evaluated per call in the call scope.
    void compileSingleExpr(const ast::Expr& e) { compileExpr(e); emit(Op::Return); }

private:
    // --- emit / operand tables ---
    std::size_t emit(Op op, uint32_t a = 0, SourceSpan span = {}) {
        proto_.code.push_back(Instr{op, a, span});
        return proto_.code.size() - 1;
    }
    uint32_t here() const { return static_cast<uint32_t>(proto_.code.size()); }
    void patch(std::size_t at, uint32_t target) { proto_.code[at].a = target; }

    uint32_t addConst(Handle h) {
        std::string key = scalarConstKey(h);  // dedup repeated scalar literals -> one consts slot
        if (!key.empty()) {
            auto it = constDedup_.find(key);
            if (it != constDedup_.end()) return it->second;
        }
        proto_.consts.push_back(h);
        vm_.pushTemp(h);  // rooted while compiling; the VM pins it permanently once the Proto is kept
        uint32_t idx = static_cast<uint32_t>(proto_.consts.size() - 1);
        if (!key.empty()) constDedup_.emplace(key, idx);
        return idx;
    }
    // Canonical dedup key for a scalar constant. Empty for a non-scalar (never deduped). Floats key on
    // exact bits so -0.0/0.0 and distinct NaNs never collapse into one shared constant.
    std::string scalarConstKey(Handle h) const {
        const Object& o = vm_.arena().deref(h);
        switch (o.kind()) {
            case ValueKind::None: return "N";
            case ValueKind::Bool: return static_cast<const BoolVal&>(o).value() ? "B1" : "B0";
            case ValueKind::Integer: return "I" + std::to_string(static_cast<const IntVal&>(o).value());
            case ValueKind::Float:
                return "F" + std::to_string(std::bit_cast<uint64_t>(static_cast<const FloatVal&>(o).value()));
            case ValueKind::String: return "S" + static_cast<const StrVal&>(o).value();
            default: return std::string();
        }
    }
    uint32_t addName(const std::string& n) {
        for (std::size_t i = 0; i < proto_.names.size(); ++i)
            if (proto_.names[i] == n) return static_cast<uint32_t>(i);
        proto_.names.push_back(n);
        return static_cast<uint32_t>(proto_.names.size() - 1);
    }
    // Pre-parse a constant f-string format spec once, at compile time. A MALFORMED constant spec is
    // NOT a compile error (the docs classify it as a runtime error): store it deferred so FormatValue
    // re-parses it at run time and throws exactly as before.
    uint32_t addFormatSpec(const std::string& spec) {
        FormatSpec fs;
        try { fs = parseFormatSpec(spec); }
        catch (const KiritoError&) { fs = FormatSpec{}; fs.deferred = true; fs.raw = spec; fs.isEmpty = spec.empty(); }
        proto_.formatSpecs.push_back(std::move(fs));
        return static_cast<uint32_t>(proto_.formatSpecs.size() - 1);
    }
    uint32_t addUnpack(uint32_t count, int starIndex) {
        proto_.unpacks.push_back(UnpackSpec{count, starIndex});
        return static_cast<uint32_t>(proto_.unpacks.size() - 1);
    }
    // Emit a CheckAnnotation over the operand-stack top (the value stays). Used by the inliner to enforce
    // an annotated parameter or return type inside a spliced InlineFunction body.
    void emitCheckAnnotation(const ast::AnnList& ann, const std::string& name, bool isReturn, SourceSpan span) {
        if (ann.empty()) return;
        proto_.annotationChecks.push_back(AnnotationCheck{ann, name, isReturn});
        emit(Op::CheckAnnotation, static_cast<uint32_t>(proto_.annotationChecks.size() - 1), span);
    }
    // A resolver-annotated (depth, index) env reference -> a LoadVar/AssignVar operand.
    uint32_t addEnvVar(const ast::NameExpr& e) {
        proto_.envVars.push_back(EnvVarRef{static_cast<uint16_t>(e.envDepth),
                                           static_cast<uint32_t>(e.envIndex), e.name});
        return static_cast<uint32_t>(proto_.envVars.size() - 1);
    }
    void emitCall0(SourceSpan span) {  // call the value on top of stack with no arguments
        proto_.calls.push_back(CallSpec{0, {}});
        emit(Op::Call, static_cast<uint32_t>(proto_.calls.size() - 1), span);
    }

    // --- slot-addressed locals -------------------------------------------------------------------
    // A function body's non-captured, non-parameter locals get a frame slot (direct array index at
    // run time) instead of a name lookup. Captured locals (referenced by a nested function/class) and
    // parameters stay name-based — they live in the scope's vars_, where closures and the call binder
    // find them. Module and class bodies never enable slots (slotsEnabled_ stays false): class bodies
    // rely on scope.locals() to harvest methods, and module scopes are dynamic.
    void assignLocalSlots(const ast::FunctionExpr& fn, const ast::Block& body) {
        slotsEnabled_ = true;
        NameSet captured = capturedLocals(fn.params, body);
        NameSet params;
        // Non-captured parameters get frame slots FIRST (slots 0..k-1, in parameter order) so the call
        // binder can place argument values into them by position. proto_.paramSlots[p] records each
        // param's slot (or -1 when the param is captured and must stay name-based in the scope env).
        proto_.paramSlots.reserve(fn.params.size());
        for (const auto& p : fn.params) {
            params.insert(p.name);
            if (!captured.count(p.name)) proto_.paramSlots.push_back(static_cast<int>(defineSlot(p.name)));
            else proto_.paramSlots.push_back(-1);
        }
        NameSet decls;
        collectBlockDecls(body, decls);
        for (const auto& name : decls)
            if (!captured.count(name) && !params.count(name)) defineSlot(name);
        // Captured non-param locals live in the scope's EnvValue (a nested closure reaches them), at
        // fixed indices AFTER the parameters. Record them in the SAME deterministic order the resolver
        // uses to assign their (depth, index), so the runtime pre-declares slot i for the name the
        // resolver addressed as index P+i. Read via LoadVar; declared via StoreName into the slot.
        for (const auto& name : collectBlockDeclsOrdered(body))
            if (captured.count(name) && !params.count(name)) proto_.envSlots.push_back(name);
    }
    // A class body is not slotted (its names are harvested by name into the class), but every top-level
    // name it binds lives in the class-scope EnvValue at a fixed index, so a method reading a sibling
    // method / class var by bare name compiles to a direct LoadVar. Record them in the SAME order the
    // resolver assigns their indices and the runtime pre-declares them (collectBlockDeclsOrdered).
    void collectClassEnvSlots(const ast::Block& body) {
        for (const auto& name : collectBlockDeclsOrdered(body)) proto_.envSlots.push_back(name);
    }
    uint32_t defineSlot(const std::string& name) {
        uint32_t slot = nextSlot_++;
        slotOf_.emplace(name, slot);
        proto_.localNames.push_back(name);  // localNames[slot] == name
        return slot;
    }
    int slotOf(const std::string& name) const {
        auto it = slotOf_.find(name);
        return it == slotOf_.end() ? -1 : static_cast<int>(it->second);
    }
    // A compiler-generated hidden local ($withN): always slottable inside a function scope.
    void ensureHiddenSlot(const std::string& name) {
        if (slotsEnabled_ && slotOf(name) < 0) defineSlot(name);
    }
    // Force a real frame slot for a hidden inline body-local EVEN at module scope (where slotsEnabled_ is
    // false), so LoadLocal's undefined-check applies and a ClearLocal can reset it per inline entry — the
    // frame reserves localCount slots regardless of scope. `display` is the ORIGINAL user name, stored as
    // the slot's localName so a "not defined" error reads `b`, not the mangled `$inlN_loc_b`. Returns the slot.
    uint32_t forceHiddenSlot(const std::string& hidden, const std::string& display) {
        int s = slotOf(hidden);
        if (s < 0) { s = static_cast<int>(defineSlot(hidden)); proto_.localNames[static_cast<std::size_t>(s)] = display; }
        return static_cast<uint32_t>(s);
    }
    // Emit a read / declare / rebind of a name, choosing the slot fast path when the name is slotted.
    void emitLoad(const std::string& name, SourceSpan span) {
        int s = slotOf(name);
        if (s >= 0) emit(Op::LoadLocal, static_cast<uint32_t>(s), span);
        else emit(Op::LoadName, addName(name), span);
    }
    void emitStore(const std::string& name, SourceSpan span) {
        int s = slotOf(name);
        if (s >= 0) emit(Op::StoreLocal, static_cast<uint32_t>(s), span);
        else emit(Op::StoreName, addName(name), span);
    }
    void emitAssign(const std::string& name, SourceSpan span) {
        int s = slotOf(name);
        if (s >= 0) emit(Op::AssignLocal, static_cast<uint32_t>(s), span);
        else emit(Op::AssignName, addName(name), span);
    }

    // --- function inlining (compile-time, hygienic; the transform is gated by vm_.inliningEnabled()) ---
    // v1 inlines a directly-called lambda literal that is capture-free (references only its params +
    // globals), a single `return EXPR`, flat (no nested function literal), unannotated, at exact
    // positional arity. Such a call becomes: evaluate each argument once into a fresh caller frame slot,
    // then emit the body expression with param names rebound to those slots — no call frame, no scope
    // allocation, identical result. Names inside the body resolve ONLY to those slots or to globals
    // (isolation by construction); caller locals are invisible to the body and vice versa. This is the
    // shared primitive Part C (combinator lowering) reuses. Multi-statement / capturing / annotated
    // bodies are simply not v1 candidates and compile as a normal call (correct, not a fallback).
    int inlineCounter_ = 0;
    // One rebinding for a name inside an inlined body, consulted by visit(NameExpr): a PARAMETER reads a
    // unique hidden binding ($inlN_x / $cmbN_x) holding its once-evaluated argument (frame slot in a
    // function, module binding at top level; `$`-prefixed so never a module export); a CAPTURE reads the
    // enclosing variable IN PLACE via LoadVar(capDepth, capIndex) — the call site is exactly one scope
    // shallower than the lambda body, so a body capture at (envDepth, envIndex) is (envDepth-1, envIndex)
    // here. Reading a capture in place (not lifting once) matches closure-by-reference semantics and is
    // correct even when the surrounding loop mutates it between elements; the body itself cannot mutate a
    // captured variable (write-through closures are forbidden), so repeated reads are consistent.
    struct InlineBind { std::string name; std::string hidden; bool capture; uint16_t capDepth; uint32_t capIndex; };
    const std::vector<InlineBind>* inlineRebind_ = nullptr;
    NameSet constMutable_;   // names rebound/redeclared in this body -> NOT an immutable const-fn binding
    using ConstFnTable = fum::unordered_map<std::string, const ast::FunctionExpr*>;
    ConstFnTable constLambdaDefs_;                        // f -> its literal (inlinable)
    std::vector<const ast::FunctionExpr*> inlineStack_;   // lambdas currently being inlined (cycle guard)
    static constexpr std::size_t kMaxInlineDepth = 8;     // backstop vs mutual recursion / code-size blowup
    // Active multi-statement inline bodies (innermost = back()). A `return` inside such a body does NOT
    // emit Op::Return (which would exit the CALLER); it unwinds the body's own frames, leaves its value on
    // the stack and jumps to the body's single exit label. frameBoundary is frames_.size() at entry: the
    // frames below it belong to the caller and stay active.
    struct InlineReturn { std::size_t frameBoundary; std::vector<std::size_t>* exitJumps; };
    std::vector<InlineReturn> inlineReturns_;
    // The hidden binding for a body name (parameter -> $arg, body-local -> $loc) in the active inline
    // frame, used to REDIRECT its stores/assignments; captures are read-only, so excluded. Reads go
    // through visit(NameExpr) directly.
    const InlineBind* inlineBindFor(const std::string& name) const {
        if (!inlineRebind_) return nullptr;
        for (const auto& b : *inlineRebind_) if (b.name == name && !b.capture) return &b;
        return nullptr;
    }

    // The const helper a callee NAME denotes here, or nullptr. Inside a spliced body a parameter or
    // body-local hides a same-named helper of the enclosing scope, exactly as it would in a real call. A
    // CAPTURE of the name stays eligible: the tables only hold helpers declared in the scope being
    // compiled, and a name has one binding per scope, so the capture is that helper.
    const ast::FunctionExpr* constHelper(const std::string& name, const ConstFnTable& defs) const {
        if (inlineBindFor(name)) return nullptr;
        auto it = defs.find(name);
        return it == defs.end() ? nullptr : it->second;
    }

    // A throw records the call depth it happened at, which is how an iterator tells a StopIteration raised
    // by `_next_` itself from one leaking out of a helper. Spliced bodies have no frame of their own, so
    // the operand carries how many real calls they stand for.
    void emitThrow(Op op, SourceSpan span) { emit(op, static_cast<uint32_t>(inlineStack_.size()), span); }

    bool inlineBlocked(const ast::FunctionExpr* fn) const {
        if (inlineStack_.size() >= kMaxInlineDepth) return true;
        for (const ast::FunctionExpr* f : inlineStack_) if (f == fn) return true;  // already inlining it -> cycle
        return false;
    }

    uint32_t addEnvVarRaw(uint16_t depth, uint32_t index, const std::string& name) {
        proto_.envVars.push_back(EnvVarRef{depth, index, name});
        return static_cast<uint32_t>(proto_.envVars.size() - 1);
    }

    // The body expression of an inline-eligible lambda, or nullptr, filling `caps` with the captured
    // NameExprs (enclosing variables the body reads). Eligible = a single `return EXPR`, flat (no nested
    // function literal), unannotated, no parameter defaults/varargs, and every non-param reference is a
    // genuine global or an env-indexed capture (inlineBodyScan). Arity/context are the CALLER's concern.
    const ast::Expr* lambdaInlineBody(const ast::FunctionExpr& fn, std::vector<const ast::NameExpr*>& caps) const {
        if (!vm_.inliningEnabled() || !fn.returnAnnotation.empty()) return nullptr;
        for (const auto& p : fn.params)
            if (!p.annotation.empty() || p.defaultValue) return nullptr;
        if (fn.body.size() != 1) return nullptr;
        const auto* r = dynamic_cast<const ast::ReturnStmt*>(fn.body[0].get());
        if (!r || !r->value) return nullptr;
        NameSet params;
        for (const auto& p : fn.params) params.insert(p.name);
        if (!kirito::inlineBodyScan(*r->value, params, caps)) return nullptr;
        return r->value.get();
    }

    // Resolve a call's callee to an inline-eligible lambda — a literal `(Function...)(...)` or a NameExpr
    // bound to an immutable const-fn (var f = <literal>, never rebound). Returns the body + sets fnOut +
    // fills caps; nullptr if not a candidate. Recursion needs no special guard: a self/peer-referencing
    // body captures a non-global name; that capture reads a stale enclosing slot only if... in fact a
    // recursive const-fn `f` references `f`, which is env-indexed at the DEFINING scope and would be
    // relocated correctly — but `f` is not yet assigned when inlined, so we exclude a callee that
    // captures its own binding name below.
    const ast::Expr* inlineBodyIfCandidate(const ast::CallExpr& e, const ast::FunctionExpr*& fnOut,
                                           std::vector<const ast::NameExpr*>& caps) const {
        const ast::FunctionExpr* fn = dynamic_cast<const ast::FunctionExpr*>(e.callee.get());
        const std::string* boundName = nullptr;
        if (!fn)
            if (const auto* nm = dynamic_cast<const ast::NameExpr*>(e.callee.get()))
                if ((fn = constHelper(nm->name, constLambdaDefs_))) boundName = &nm->name;
        if (!fn || e.args.size() != fn->params.size() || inlineBlocked(fn)) return nullptr;  // arity + cycle guard
        for (const auto& a : e.args)
            if (!a.name.empty() || dynamic_cast<const ast::StarExpr*>(a.value.get())) return nullptr;  // no kw/starred
        const ast::Expr* body = lambdaInlineBody(*fn, caps);
        if (!body) return nullptr;
        // A const-fn that captures its OWN binding name is recursive — not inlinable (the binding is not
        // yet defined when we splice the body, and inlining would loop). Fall back to a normal call.
        if (boundName)
            for (const ast::NameExpr* c : caps) if (c->name == *boundName) return nullptr;
        fnOut = fn;
        return body;
    }

    // The InlineFunction (mustInline) callee of this call — a literal `(InlineFunction...)(...)` or a
    // NameExpr bound to a const `var f = InlineFunction(...)` — or nullptr. Used to enforce the
    // inline-or-loud-error guarantee: reached only after inlineBodyIfCandidate has already DECLINED to
    // inline, so a non-null result here means the guaranteed inline failed and must be a compile error.
    const ast::FunctionExpr* mustInlineCallee(const ast::CallExpr& e) const {
        if (const auto* fn = dynamic_cast<const ast::FunctionExpr*>(e.callee.get()))
            return fn->mustInline ? fn : nullptr;
        if (const auto* nm = dynamic_cast<const ast::NameExpr*>(e.callee.get()))
            return constHelper(nm->name, constMustInlineDefs_);
        return nullptr;
    }

    // Diagnose exactly why a guaranteed InlineFunction call could not inline and throw the matching compile
    // error (a function body compiles at its first call, so a `try` around that call can catch it). Messages
    // follow Kirito's bare lowercase what:why(how-to-fix) idiom. Only reached under inliningEnabled();
    // --no-inline demotes InlineFunction to a plain Function so none of these fire.
    [[noreturn]] void throwInlineFailure(const ast::CallExpr& e, const ast::FunctionExpr& fn) const {
        std::string nm = fn.name.empty() ? std::string("<anonymous>") : fn.name;
        // Reached only after BOTH the single-expression and the multi-statement candidacy declined —
        // keyword args, defaults, annotations, and arity are handled during binding, so they are NOT
        // failure reasons here. What remains: the depth/recursion guards or a body shape that cannot be
        // spliced. (A starred call argument cannot occur — `f(*xs)` is a parse error; there is no
        // call-site splat — so no guard for it.) One SSOT recursion message covers self- AND mutual
        // recursion (both a direct cycle on inlineStack_ and a const-fn whose body captures its own name).
        const std::string recMsg = "cannot inline InlineFunction '" + nm + "': it is recursive (an "
            "InlineFunction must be a direct, non-recursive call — use Function for a recursive helper)";
        if (inlineStack_.size() >= kMaxInlineDepth)
            throw KiritoError("cannot inline InlineFunction '" + nm + "': inlining depth limit reached — "
                              "use Function", e.span);
        for (const ast::FunctionExpr* f : inlineStack_)
            if (f == &fn) throw KiritoError(recMsg, e.span);
        std::vector<const ast::NameExpr*> caps;
        NameSet bodyLocals;
        kirito::collectBlockDecls(fn.body, bodyLocals);
        NameSet lp = bodyLocals;
        for (const auto& p : fn.params) lp.insert(p.name);
        kirito::inlineMultiScanBlock(fn.body, lp, caps);   // best-effort caps for the recursion message
        if (const auto* nmExpr = dynamic_cast<const ast::NameExpr*>(e.callee.get()))
            for (const ast::NameExpr* c : caps)
                if (c->name == nmExpr->name) throw KiritoError(recMsg, e.span);
        throw KiritoError("cannot inline InlineFunction '" + nm + "': its body cannot be inlined in this version "
                          "(it uses a class, a nested function, a parameter default that reads "
                          "an enclosing name, or a name that is not a parameter, local, global, or capture) — "
                          "use Function", e.span);
    }

    // Record `var f = <inline-eligible function literal>` as an immutable const-fn binding, so later
    // calls `f(x)` in this scope inline. Only when f is never rebound/redeclared (constMutable_).
    void trackConstLambda(const ast::VarDeclStmt& s) {
        if (s.names.size() != 1 || s.starIndex != -1 || s.forceUnpack) return;
        const auto* fn = dynamic_cast<const ast::FunctionExpr*>(s.init.get());
        if (!fn || constMutable_.count(s.names[0])) return;
        // An InlineFunction const-binding is recorded even when its body is not single-return inlinable,
        // so a later call still raises the must-inline error (rather than silently compiling a call).
        if (fn->mustInline) constMustInlineDefs_[s.names[0]] = fn;
        std::vector<const ast::NameExpr*> caps;
        if (lambdaInlineBody(*fn, caps)) constLambdaDefs_[s.names[0]] = fn;
    }

    // A lambda literal that can be spliced into a loop over a builtin's iterable: inline-eligible, with the
    // element as its only parameter, and not already being spliced (cycle guard).
    struct ElementLambda {
        const ast::FunctionExpr* fn = nullptr;
        const ast::Expr* body = nullptr;
        std::vector<const ast::NameExpr*> caps;
    };
    std::optional<ElementLambda> elementLambda(const ast::Expr& callback) const {
        ElementLambda out;
        out.fn = dynamic_cast<const ast::FunctionExpr*>(&callback);
        if (!out.fn || out.fn->params.size() != 1 || inlineBlocked(out.fn)) return std::nullopt;
        out.body = lambdaInlineBody(*out.fn, out.caps);
        if (!out.body) return std::nullopt;
        return out;
    }

    // Combinator lowering (Part C): a lambda literal passed as `map`/`filter`'s callback, inline-eligible
    // and taking exactly one parameter (the element). Guarded so a user shadow of `map`/`filter` (which
    // resolves to a local, not the builtin slot) is never lowered.
    enum class Combinator { None, Map, Filter };
    Combinator recognizeForCombinator(const ast::Expr& iterable, ElementLambda& callbackOut,
                                      const ast::Expr*& srcOut) const {
        if (!vm_.inliningEnabled()) return Combinator::None;
        const auto* call = dynamic_cast<const ast::CallExpr*>(&iterable);
        if (!call || call->args.size() != 2) return Combinator::None;
        for (const auto& a : call->args)
            if (!a.name.empty() || dynamic_cast<const ast::StarExpr*>(a.value.get())) return Combinator::None;
        const auto* callee = dynamic_cast<const ast::NameExpr*>(call->callee.get());
        if (!callee || callee->builtinSlot < 0) return Combinator::None;   // must be the BUILTIN, not a shadow
        Combinator which = callee->name == "map" ? Combinator::Map
                         : callee->name == "filter" ? Combinator::Filter : Combinator::None;
        if (which == Combinator::None) return Combinator::None;
        auto callback = elementLambda(*call->args[0].value);
        if (!callback) return Combinator::None;
        callbackOut = std::move(*callback); srcOut = call->args[1].value.get();
        return which;
    }

    // Splice a per-element callback: element=pop, push its result. Returns the hidden binding that still
    // holds the element.
    std::string emitElementLambda(const ElementLambda& callback, SourceSpan span) {
        const std::string elem = "$cmb" + std::to_string(inlineCounter_++) + "_" + callback.fn->params[0].name;
        ensureHiddenSlot(elem);
        emitStore(elem, span);
        std::vector<InlineBind> binds{InlineBind{callback.fn->params[0].name, elem, false, 0, 0}};
        addCaptureBinds(callback.caps, binds);             // captures read in place per element (LoadVar)
        const auto* prev = inlineRebind_;
        inlineRebind_ = &binds;
        inlineStack_.push_back(callback.fn);
        compileExpr(*callback.body);
        inlineStack_.pop_back();
        inlineRebind_ = prev;
        return elem;
    }

    // A single-iterable `min`/`max` or `sorted` whose `key` is an inline-eligible lambda literal, as a loop
    // with the key spliced in. The comparison and the sort are the builtins' own (extremumReplaces,
    // sortByKeys), and everything runs in the same order as in a call. False: not such a call, nothing emitted.
    bool tryEmitKeyedReduction(const ast::CallExpr& e) {
        const auto* callee = dynamic_cast<const ast::NameExpr*>(e.callee.get());
        if (!callee || callee->builtinSlot < 0 || e.args.size() < 2 || !e.args[0].name.empty()) return false;
        const bool isSorted = callee->name == "sorted", wantMax = callee->name == "max";
        if (!isSorted && !wantMax && callee->name != "min") return false;
        const ast::Expr* key = nullptr;
        bool reverse = false, sawReverse = false;
        for (std::size_t i = 1; i < e.args.size(); ++i) {
            const auto& arg = e.args[i];
            if (!key && (arg.name == "key" || (isSorted && i == 1 && arg.name.empty()))) { key = arg.value.get(); continue; }
            // Only a literal `reverse`: anything else has an evaluation order and a type to check.
            const auto* literal = dynamic_cast<const ast::LiteralExpr*>(arg.value.get());
            const bool* flag = literal ? std::get_if<bool>(&literal->value) : nullptr;
            if (!isSorted || sawReverse || !flag || arg.name != "reverse") return false;
            reverse = *flag;
            sawReverse = true;
        }
        if (!key) return false;
        const auto callback = elementLambda(*key);
        if (!callback) return false;

        const uint32_t notIterable = addName(callee->name + "() argument is not iterable");
        if (isSorted) {                                    // [keys, items]
            emit(Op::BuildList, 0, e.span);
            compileExpr(*e.args[0].value);
            emit(Op::Materialize, notIterable, e.span);    // a key function must not see the source change
            emit(Op::Dup);
            emit(Op::GetIter, 0, e.span);
        } else {                                           // [best, bestKey]
            emit(Op::LoadUndefined);
            emit(Op::LoadUndefined);
            compileExpr(*e.args[0].value);
            emit(Op::GetIter, notIterable + 1, e.span);
        }
        const uint32_t top = here();
        const std::size_t exit = emit(Op::ForIter, 0, e.span);
        if (!isSorted) emit(Op::Dup);                      // the item itself, for ExtremumStep
        emitElementLambda(*callback, e.span);
        if (isSorted) emit(Op::AppendKey, 0, e.span);
        else emit(Op::ExtremumStep, wantMax, e.span);
        emit(Op::Jump, top);
        patch(exit, here());
        if (isSorted) emit(Op::SortByKeys, reverse, e.span);
        else emit(Op::ExtremumEnd, wantMax, e.span);
        return true;
    }

    // Append capture rebindings (deduped by name): a body capture at (envDepth, envIndex) reads the
    // enclosing variable in place at the call site via LoadVar(envDepth-1, envIndex).
    void addCaptureBinds(const std::vector<const ast::NameExpr*>& caps, std::vector<InlineBind>& binds) {
        for (const ast::NameExpr* c : caps) {
            bool seen = false;
            for (const auto& b : binds) if (b.name == c->name) { seen = true; break; }
            if (seen) continue;
            binds.push_back(InlineBind{c->name, "", true, static_cast<uint16_t>(c->envDepth - 1),
                                       static_cast<uint32_t>(c->envIndex)});
        }
    }

    void emitInlinedCall(const ast::CallExpr& e, const ast::FunctionExpr& fn, const ast::Expr& body,
                         const std::vector<const ast::NameExpr*>& caps) {
        int n = inlineCounter_++;
        std::vector<InlineBind> binds;
        binds.reserve(fn.params.size() + caps.size());
        for (std::size_t i = 0; i < fn.params.size(); ++i) {
            compileExpr(*e.args[i].value);   // evaluate the argument ONCE, in order, in the caller context
            std::string hidden = "$inl" + std::to_string(n) + "_" + fn.params[i].name;
            ensureHiddenSlot(hidden);        // frame slot inside a function; a module binding at top level
            emitStore(hidden, e.span);
            binds.push_back(InlineBind{fn.params[i].name, hidden, false, 0, 0});
        }
        addCaptureBinds(caps, binds);
        const auto* prev = inlineRebind_;   // save/restore supports nested inlines
        inlineRebind_ = &binds;
        inlineStack_.push_back(&fn);        // cycle guard: a nested inline of the same lambda falls back
        compileExpr(body);                  // the body value is left on the stack = the call's result
        inlineStack_.pop_back();
        inlineRebind_ = prev;
    }

    // The InlineFunction (opt-in) MULTI-STATEMENT candidacy: a body without a class or nested function
    // (see inlineMultiScanBlock), non-recursive, within the depth cap. Keyword
    // arguments, parameter defaults, and type annotations ARE supported (bound + checked in
    // emitInlinedMultiCall); a starred arg is not. Arity/keyword validity is enforced during binding, so
    // it is NOT screened here — this gate is about whether the body shape can be spliced at all. Fills
    // caps + bodyLocals. A default's own referenced names are scanned during emission, not here.
    bool multiInlineCandidate(const ast::CallExpr& e, const ast::FunctionExpr& fn,
                              std::vector<const ast::NameExpr*>& caps, NameSet& bodyLocals) const {
        if (!vm_.inliningEnabled() || inlineBlocked(&fn)) return false;
        for (const auto& a : e.args)
            if (dynamic_cast<const ast::StarExpr*>(a.value.get())) return false;   // no *args splatting
        kirito::collectBlockDecls(fn.body, bodyLocals);
        for (const auto& p : fn.params) bodyLocals.erase(p.name);   // redeclared: the same binding as the parameter
        NameSet lp = bodyLocals;
        for (const auto& p : fn.params) lp.insert(p.name);
        if (!kirito::inlineMultiScanBlock(fn.body, lp, caps)) return false;
        // A default expression may read earlier parameters, captures, or globals — scan it under the same
        // name set (params + locals) so a default that reads an unresolvable name is rejected up front.
        for (const auto& p : fn.params)
            if (p.defaultValue && !kirito::inlineBodyScan(*p.defaultValue, lp, caps)) return false;
        if (const auto* nm = dynamic_cast<const ast::NameExpr*>(e.callee.get()))
            for (const ast::NameExpr* c : caps) if (c->name == nm->name) return false;  // const-fn recursion
        return true;
    }

    void emitInlinedMultiCall(const ast::CallExpr& e, const ast::FunctionExpr& fn,
                              const std::vector<const ast::NameExpr*>& caps, const NameSet& bodyLocals) {
        int n = inlineCounter_++;
        std::string who = fn.name.empty() ? std::string("<anonymous>") : fn.name;
        std::size_t np = fn.params.size();
        std::vector<bool> bound(np, false);
        std::vector<std::string> slot(np);
        auto slotName = [&](std::size_t i) { return "$inl" + std::to_string(n) + "_" + fn.params[i].name; };

        // 1. Explicit arguments — matched positional-then-keyword like the runtime binder, evaluated ONCE
        //    in call-site SOURCE ORDER, in the CALLER context (inlineRebind_ still points at the caller's
        //    frame). Arity / unknown-keyword / duplicate errors are compile-time.
        std::size_t pos = 0;
        for (const auto& arg : e.args) {
            std::size_t idx;
            if (arg.name.empty()) {
                if (pos >= np)
                    throw KiritoError("InlineFunction '" + who + "' takes " + std::to_string(np) +
                                      " positional argument(s) but more were given", e.span);
                idx = pos++;
            } else {
                idx = np;
                for (std::size_t i = 0; i < np; ++i) if (fn.params[i].name == arg.name) { idx = i; break; }
                if (idx == np)
                    throw KiritoError("InlineFunction '" + who + "' got an unexpected keyword argument '" +
                                      arg.name + "'", e.span);
                if (bound[idx])
                    throw KiritoError("InlineFunction '" + who + "' got multiple values for argument '" +
                                      arg.name + "'", e.span);
            }
            compileExpr(*arg.value);
            std::string hidden = slotName(idx);
            ensureHiddenSlot(hidden);
            emitStore(hidden, e.span);
            slot[idx] = hidden;
            bound[idx] = true;
        }

        // 2. Activate the inline frame's parameter + capture rebinds BEFORE compiling defaults, so a
        //    default expression reads an earlier parameter via its $arg slot / a captured name via $cap.
        std::vector<InlineBind> binds;
        for (std::size_t i = 0; i < np; ++i)
            if (bound[i]) binds.push_back(InlineBind{fn.params[i].name, slot[i], false, 0, 0});
        addCaptureBinds(caps, binds);
        const auto* prev = inlineRebind_;
        inlineRebind_ = &binds;

        // 3. Fill unbound parameters from their defaults, in PARAM order, in the CALLEE context; a missing
        //    required parameter is a compile error. Each filled default is added to the rebind so a later
        //    default can read it.
        for (std::size_t i = 0; i < np; ++i) {
            if (bound[i]) continue;
            if (!fn.params[i].defaultValue)
                throw KiritoError("InlineFunction '" + who + "' missing required argument '" +
                                  fn.params[i].name + "'", e.span);
            std::string hidden = slotName(i);
            ensureHiddenSlot(hidden);
            compileExpr(*fn.params[i].defaultValue);
            emitStore(hidden, e.span);
            slot[i] = hidden;
            bound[i] = true;
            binds.push_back(InlineBind{fn.params[i].name, hidden, false, 0, 0});
        }

        // 4. Enforce parameter annotations in PARAM order (matching the runtime binder), reusing the same
        //    annotationSatisfied predicate via CheckAnnotation (peek the bound value, no bytecode reimpl).
        for (std::size_t i = 0; i < np; ++i)
            if (!fn.params[i].annotation.empty()) {
                emitLoad(slot[i], e.span);
                emitCheckAnnotation(fn.params[i].annotation, fn.params[i].name, false, e.span);
                emit(Op::Pop);
            }

        // 5. Body-declared locals: a fresh hidden FRAME SLOT each ($inlN_loc_<name>), forced even at module
        //    scope so it is slot-addressed (never clobbers a caller local or a real global) and can be
        //    RESET to "undefined" per inline entry — a body-local shares the caller's frame, so without a
        //    reset a looped call site would leak the previous iteration's value into a path where the var
        //    did not execute (a silent stale read vs. a normal call's "not defined").
        std::vector<uint32_t> localSlots;
        localSlots.reserve(bodyLocals.size());
        for (const auto& name : bodyLocals) {
            std::string hidden = "$inl" + std::to_string(n) + "_loc_" + name;
            localSlots.push_back(forceHiddenSlot(hidden, name));
            binds.push_back(InlineBind{name, hidden, false, 0, 0});
        }
        for (uint32_t sl : localSlots) emit(Op::ClearLocal, sl, e.span);   // fresh "not defined" each entry

        // 6. Emit the body with return-lowering (return -> value on the stack + jump to the exit label).
        inlineStack_.push_back(&fn);
        std::vector<std::size_t> exitJumps;
        inlineReturns_.push_back(InlineReturn{frames_.size(), &exitJumps});
        compileBlock(fn.body);
        emit(Op::LoadNone, 0, e.span);   // the no-explicit-return fall-through path yields None
        uint32_t exit = here();          // every body `return` jumped here with its value on the stack
        for (std::size_t j : exitJumps) patch(j, exit);
        inlineReturns_.pop_back();
        inlineStack_.pop_back();
        // 7. Enforce the return annotation on the result now on the stack (no-op if unannotated). Attribute
        //    a violation to the CALL SITE (e.span), matching the parameter checks and a normal call — not
        //    the function's definition line.
        emitCheckAnnotation(fn.returnAnnotation, "", true, e.span);
        inlineRebind_ = prev;            // one value now on the stack = the call result
    }

    // Fused `for VAR in map/filter(LAMBDA, SRC): BODY`: iterate SRC directly and inline the callback per
    // element — no combinator view, no per-element call. Mirrors visit(ForStmt)'s cursor/frame handling
    // so break/continue and the operand-stack height behave exactly as in a normal for-loop.
    void emitFusedForCombinator(const ast::ForStmt& s, Combinator which, const ElementLambda& callback,
                                const ast::Expr& src) {
        compileExpr(src);
        emit(Op::GetIter, 0, s.span);
        uint32_t top = here();
        std::size_t exit = emit(Op::ForIter, 0, s.span);   // element on stack, or jump to end when exhausted
        const std::string elem = emitElementLambda(callback, s.span);
        std::size_t skip = 0;
        if (which == Combinator::Filter) {
            skip = emit(Op::PopJumpIfFalse, 0, s.span);    // predicate false -> resume with the next element
            emitLoad(elem, s.span);                        // predicate true -> the element is the loop value
        }
        emitStoreRebound(s.vars[0], s.span);               // map: the mapped value; filter: the element
        frames_.push_back(CFrame{CFrame::Loop, 1, {}, {}, nullptr});   // cursor live: break must pop it
        compileBlock(s.body);
        emit(Op::Jump, top);
        if (which == Combinator::Filter) patch(skip, top);
        uint32_t end = here();
        patch(exit, end);
        for (std::size_t j : frames_.back().breaks) patch(j, end);
        for (std::size_t j : frames_.back().continues) patch(j, top);
        frames_.pop_back();
        emit(Op::ClearResult);
    }

    // Compile-time fold of a CONSTANT `switch` case-label expression to its value, reusing the VM's own
    // operators so `case 3 + 4` / `case -1` / `case "a" + "b"` produce a value bit-identical to what the
    // same expression yields at run time. Returns nullopt if the label reads runtime state (a name /
    // call / index / member / collection literal) — that is a compile error at the call site. A constant
    // that ERRORS while folding (e.g. `case 1 / 0`) throws here, which is exactly the desired outcome.
    std::optional<Handle> foldConstValue(const ast::Expr& e) {
        if (const auto* lit = dynamic_cast<const ast::LiteralExpr*>(&e)) {
            if (std::holds_alternative<std::monostate>(lit->value)) return vm_.none();
            if (std::holds_alternative<bool>(lit->value)) return vm_.makeBool(std::get<bool>(lit->value));
            if (std::holds_alternative<int64_t>(lit->value)) return vm_.makeInt(std::get<int64_t>(lit->value));
            if (std::holds_alternative<double>(lit->value)) return vm_.makeFloat(std::get<double>(lit->value));
            if (std::holds_alternative<std::string>(lit->value)) return vm_.makeString(std::get<std::string>(lit->value));
            return std::nullopt;
        }
        if (const auto* un = dynamic_cast<const ast::UnaryExpr*>(&e)) {
            auto oh = foldConstValue(*un->operand);
            if (!oh) return std::nullopt;
            RootScope rs(vm_); rs.add(*oh);                    // keep the operand across the allocating op
            return applyUnaryOp(vm_, un->op, *oh);
        }
        if (const auto* bin = dynamic_cast<const ast::BinaryExpr*>(&e)) {
            auto lh = foldConstValue(*bin->lhs);
            if (!lh) return std::nullopt;
            RootScope rs(vm_); rs.add(*lh);
            auto rh = foldConstValue(*bin->rhs);
            if (!rh) return std::nullopt;
            rs.add(*rh);
            return applyBinaryOp(vm_, bin->op, *lh, *rh);
        }
        if (const auto* lg = dynamic_cast<const ast::LogicalExpr*>(&e)) {  // and/or, short-circuit
            auto lh = foldConstValue(*lg->lhs);
            if (!lh) return std::nullopt;
            bool lt = vm_.arena().deref(*lh).truthy();
            if (lg->isAnd ? !lt : lt) return lh;               // `and` keeps a falsy left; `or` a truthy left
            return foldConstValue(*lg->rhs);
        }
        return std::nullopt;                                   // a name/call/index/member/… reads state
    }
    // The switch-dispatch key of a constant case label, or nullopt if it is non-constant or the folded
    // value is not a hashable scalar. Uses scalarSwitchKey so the key agrees with the subject's at run time.
    std::optional<std::string> foldConstKey(const ast::Expr& e) {
        auto h = foldConstValue(e);
        if (!h) return std::nullopt;
        return scalarSwitchKey(vm_, *h);
    }

    // Constant folding for general expressions: if `e` is a constant scalar expression, emit one
    // LoadConst and return true. A fold that would THROW (e.g. `1 / 0`) is left for runtime, so
    // try/catch and dead-code-not-reached semantics are preserved; an oversized folded String is also
    // left un-folded so the const pool can't be bloated (mirrors kMaxRepeat's intent).
    static constexpr std::size_t kMaxFoldString = 4096;
    bool tryEmitFolded(const ast::Expr& e) {
        std::optional<Handle> h;
        try { h = foldConstValue(e); }
        catch (const KiritoError&) { return false; }   // keep the error at runtime (catchable)
        if (!h) return false;
        // Size-check the folded value under a RootScope that pins `h` across the deref, then CLOSE that
        // scope BEFORE addConst. addConst's own pushTemp is what keeps the constant rooted for the rest
        // of compilation, and ~RootScope truncates the SHARED tempRoots_ stack (popTempTo) — so calling
        // addConst inside the scope would let ~RootScope pop addConst's root the instant this returns,
        // leaving a non-interned folded const (large Int/Float/String) unrooted until a later compile-
        // time GC sweeps it → runtime "dangling handle (stale generation)". No arena allocation happens
        // between the scope closing and addConst's pushTemp, so `h` stays live across the gap.
        {
            RootScope rs(vm_); rs.add(*h);
            const Object& v = vm_.arena().deref(*h);
            if (v.kind() == ValueKind::String && static_cast<const StrVal&>(v).value().size() > kMaxFoldString)
                return false;
        }
        emit(Op::LoadConst, addConst(*h), e.span);
        return true;
    }

    // --- recursion with a depth guard (matching the parser's nesting bound) so a pathologically deep
    // AST throws a clean error (with the node's span) instead of overflowing the compiler's stack. ---
    static constexpr int kMaxDepth = 3000;  // matches the parser/evaluator nesting bound
    struct DepthScope {
        int& d;
        DepthScope(int& dd, SourceSpan sp) : d(dd) {
            if (++d > kMaxDepth) { --d; throw KiritoError("expression too deeply nested to evaluate", sp); }
        }
        ~DepthScope() { --d; }
        DepthScope(const DepthScope&) = delete;
        DepthScope& operator=(const DepthScope&) = delete;
    };
    void compileExpr(const ast::Expr& e) { DepthScope g(depth_, e.span); e.accept(*this); }
    void compileStmt(const ast::Stmt& s) { DepthScope g(depth_, s.span); s.accept(*this); }
    void compileBlock(const ast::Block& b) { for (const auto& s : b) compileStmt(*s); }

    // --- statements ---
    void visit(const ast::ExprStmt& s) override { compileExpr(*s.expr); emit(Op::SetResult); }
    void visit(const ast::DiscardStmt& s) override { compileExpr(*s.expr); emit(Op::Pop); emit(Op::ClearResult); }

    void visit(const ast::VarDeclStmt& s) override {
        if (vm_.inliningEnabled()) trackConstLambda(s);   // note an immutable `var f = fn` for later inlining
        // A const `var f = InlineFunction(...)` in a non-class scope MATERIALIZES as a normal closure (so
        // `f` is defined everywhere — a cross-scope or first-class use is a plain call, never an
        // "undefined name") AND its same-scope direct calls still inline. That one materialization is
        // exempt from the value-use ban; a class-scope method binding is not (the method ban fires).
        bool constInlineFn = false;
        if (vm_.inliningEnabled() && !classScope_ && s.names.size() == 1 && s.starIndex == -1 && !s.forceUnpack) {
            auto it = constMustInlineDefs_.find(s.names[0]);
            constInlineFn = (it != constMustInlineDefs_.end() && it->second == s.init.get());
        }
        bool savedAllow = allowInlineFnValue_;
        if (constInlineFn) allowInlineFnValue_ = true;
        compileExpr(*s.init);
        allowInlineFnValue_ = savedAllow;
        if (s.names.size() == 1 && s.starIndex == -1 && !s.forceUnpack) {
            emitStoreRebound(s.names[0], s.span);
        } else {
            emit(Op::Unpack, addUnpack(static_cast<uint32_t>(s.names.size()), s.starIndex), s.span);
            for (const auto& name : s.names) emitStoreRebound(name, s.span);  // first target on top
        }
        emit(Op::ClearResult);
    }

    // Store into a name, redirecting a body-local/parameter of an active inlined body to its hidden slot
    // (so the body never clobbers a caller local or a module global of the same name). A no-op redirect
    // outside an inline. Used by every declaration/assignment of a bare name.
    void emitStoreRebound(const std::string& name, SourceSpan span) {
        if (const InlineBind* b = inlineBindFor(name)) emitStore(b->hidden, span);
        else emitStore(name, span);
    }

    void visit(const ast::AssignStmt& s) override {
        compileExpr(*s.value);
        if (s.target->exprKind() == ast::ExprKind::Tuple) {
            const auto& tup = static_cast<const ast::TupleExpr&>(*s.target);
            int starIndex = -1;
            for (std::size_t i = 0; i < tup.elems.size(); ++i)
                if (tup.elems[i]->exprKind() == ast::ExprKind::Star) {
                    if (starIndex != -1) throw KiritoError("two starred targets in assignment", s.span);
                    starIndex = static_cast<int>(i);
                }
            emit(Op::Unpack, addUnpack(static_cast<uint32_t>(tup.elems.size()), starIndex), s.span);
            for (const auto& elem : tup.elems) {  // forward order; slot_i is on top for target i
                const ast::Expr* tgt = elem.get();
                if (tgt->exprKind() == ast::ExprKind::Star) tgt = &*static_cast<const ast::StarExpr&>(*tgt).inner;
                compileAssignTarget(*tgt, s.span);
            }
        } else {
            compileAssignTarget(*s.target, s.span);
        }
        emit(Op::ClearResult);
    }

    // Store the value already on the stack into a single target (name, index, or member).
    void compileAssignTarget(const ast::Expr& target, SourceSpan span) {
        switch (target.exprKind()) {
            case ast::ExprKind::Name: {
                const auto& n = static_cast<const ast::NameExpr&>(target);
                if (const InlineBind* b = inlineBindFor(n.name)) emitAssign(b->hidden, span);  // inlined body-local/param
                else if (n.envIndex >= 0) emit(Op::AssignVar, addEnvVar(n), span);  // rebind an indexed env slot
                else emitAssign(n.name, span);
            } break;
            case ast::ExprKind::Index: {
                const auto& idx = static_cast<const ast::IndexExpr&>(target);
                compileExpr(*idx.object);
                for (const auto& ix : idx.indices) compileExpr(*ix);   // a slice element compiles to MakeSlice
                emit(Op::SetItem, static_cast<uint32_t>(idx.indices.size()), span);
            } break;
            case ast::ExprKind::Slice: {
                // Single-axis slice assignment `obj[a:b:c] = v` -> setItem with ONE Slice key.
                const auto& sl = static_cast<const ast::SliceExpr&>(target);
                compileExpr(*sl.object);
                if (sl.start) compileExpr(*sl.start); else emit(Op::LoadNone);
                if (sl.stop) compileExpr(*sl.stop); else emit(Op::LoadNone);
                if (sl.step) compileExpr(*sl.step); else emit(Op::LoadNone);
                emit(Op::MakeSlice);
                emit(Op::SetItem, 1, span);
            } break;
            case ast::ExprKind::Member: {
                const auto& mem = static_cast<const ast::MemberExpr&>(target);
                compileExpr(*mem.object);
                emit(Op::SetAttr, addName(mem.name), span);
            } break;
            default: { throw KiritoError("invalid assignment target", span); } break;
        }
    }

    void visit(const ast::IfStmt& s) override {
        std::vector<std::size_t> endJumps;
        for (const auto& [cond, body] : s.branches) {
            compileExpr(*cond);
            std::size_t next = emit(Op::PopJumpIfFalse, 0, s.span);
            compileBlock(body);
            endJumps.push_back(emit(Op::Jump));
            patch(next, here());
        }
        if (s.orelse) compileBlock(*s.orelse);
        for (std::size_t j : endJumps) patch(j, here());
        emit(Op::ClearResult);
    }

    void visit(const ast::WhileStmt& s) override {
        uint32_t start = here();
        compileExpr(*s.cond);
        std::size_t exit = emit(Op::PopJumpIfFalse, 0, s.span);
        frames_.push_back(CFrame{CFrame::Loop, 0, {}, {}, nullptr});
        compileBlock(s.body);
        emit(Op::Jump, start);
        uint32_t end = here();
        patch(exit, end);
        for (std::size_t j : frames_.back().breaks) patch(j, end);
        for (std::size_t j : frames_.back().continues) patch(j, start);
        frames_.pop_back();
        emit(Op::ClearResult);
    }

    void visit(const ast::ForStmt& s) override {
        // Part C: `for VAR in map/filter(LAMBDA, SRC): BODY` fuses into a single loop that inlines the
        // callback per element — no MapVal/FilterVal, no per-element call. Only the single-target form is
        // lowered; anything else (or a shadowed builtin / non-lambda callback) uses the normal path.
        if (s.vars.size() == 1 && s.starIndex == -1 && !s.forceUnpack) {
            ElementLambda callback;
            const ast::Expr* src = nullptr;
            Combinator which = recognizeForCombinator(*s.iterable, callback, src);
            if (which != Combinator::None) { emitFusedForCombinator(s, which, callback, *src); return; }
        }
        compileExpr(*s.iterable);
        emit(Op::GetIter, 0, s.span);
        uint32_t top = here();
        const bool single = s.vars.size() == 1 && s.starIndex == -1 && !s.forceUnpack;
        std::size_t exit = emit(single || s.starIndex != -1 ? Op::ForIter : Op::ForIterUnpack, 0, s.span);  // exhausted -> pops the cursor, jumps to end
        if (single) {
            emitStoreRebound(s.vars[0], s.span);
        } else {
            emit(Op::Unpack, addUnpack(static_cast<uint32_t>(s.vars.size()), s.starIndex), s.span);
            for (const auto& v : s.vars) emitStoreRebound(v, s.span);  // first target on top
        }
        frames_.push_back(CFrame{CFrame::Loop, 1, {}, {}, nullptr});  // break must pop the live cursor
        compileBlock(s.body);
        emit(Op::Jump, top);
        uint32_t end = here();
        patch(exit, end);
        for (std::size_t j : frames_.back().breaks) patch(j, end);
        for (std::size_t j : frames_.back().continues) patch(j, top);
        frames_.pop_back();
        emit(Op::ClearResult);
    }

    void visit(const ast::BreakStmt&) override {
        std::size_t li = innermostLoop();
        unwindFramesAbove(li + 1);  // run finally/with cleanups between here and the loop
        for (int i = 0; i < frames_[li].unwind; ++i) emit(Op::Pop);  // drop the for-cursor
        frames_[li].breaks.push_back(emit(Op::Jump));
    }
    void visit(const ast::ContinueStmt&) override {
        std::size_t li = innermostLoop();
        unwindFramesAbove(li + 1);  // cleanups; the cursor stays (the loop's advance needs it)
        frames_[li].continues.push_back(emit(Op::Jump));
    }
    void visit(const ast::PassStmt&) override { emit(Op::ClearResult); }
    void visit(const ast::TodoStmt&) override { emit(Op::ClearResult); }

    void visit(const ast::AssertStmt& s) override {
        compileExpr(*s.cond);
        std::size_t ok = emit(Op::PopJumpIfTrue, 0, s.span);
        if (s.message) compileExpr(*s.message);
        else emit(Op::LoadConst, addConst(vm_.makeString("assertion failed")));
        emitThrow(Op::Throw, s.span);
        patch(ok, here());
        emit(Op::ClearResult);
    }

    void visit(const ast::ReturnStmt& s) override {
        if (s.value) compileExpr(*s.value);
        else emit(Op::LoadNone);
        // Inside an inlined multi-statement body a `return` yields the CALL's value, not the caller's: the
        // VM frame lives on, so the body's loop cursors must come off the operand stack (Op::Return drops
        // the whole stack instead).
        if (inlineReturns_.empty()) {
            unwindUnderResult(0, /*popLoopCursors=*/false, s.span);
            emit(Op::Return, 0, s.span);
        } else {
            const InlineReturn ir = inlineReturns_.back();   // a copy: a crossed finally may inline calls of its own
            unwindUnderResult(ir.frameBoundary, /*popLoopCursors=*/true, s.span);
            ir.exitJumps->push_back(emit(Op::Jump, 0, s.span));
        }
    }

    // Unwind the frames above `keep` while the result on top of the stack survives. If anything it crosses
    // uses the operand stack (a cleanup, or a cursor to drop), the result is parked in a hidden local, so
    // that code runs at a CLEAN operand height — exactly as emitFinallyExc parks the in-flight exception.
    // Otherwise a break/continue inside a crossed finally would Pop the result instead of a loop cursor,
    // orphaning the cursor and corrupting an enclosing loop's iteration (A04-1).
    void unwindUnderResult(std::size_t keep, bool popLoopCursors, SourceSpan span) {
        const bool park = std::any_of(frames_.begin() + static_cast<std::ptrdiff_t>(keep), frames_.end(), [&](const CFrame& f) {
            return f.cleanup || (popLoopCursors && f.unwind > 0);
        });
        if (!park) { unwindFramesAbove(keep, popLoopCursors); return; }
        const std::string result = "$ret" + std::to_string(retCounter_++);
        ensureHiddenSlot(result);
        emitStore(result, span);
        unwindFramesAbove(keep, popLoopCursors);
        emitLoad(result, span);
    }

    void visit(const ast::ThrowStmt& s) override {
        compileExpr(*s.value);
        emitThrow(Op::Throw, s.span);
    }

    // `switch SUBJECT:` — no fallthrough, exact type+value matching (`case 1` != `case 1.0`). Every case
    // label must be a COMPILE-TIME CONSTANT SCALAR: a literal, or an expression over literals that folds
    // to a scalar (`case 3 + 4`, `case -1`, `case "a" + "b"`). A label that reads runtime state (a
    // variable, a call, an index/member) is a compile error; so is a duplicate value and a non-scalar
    // constant. Because every label is a constant, the switch always compiles to a single O(1)
    // SwitchDispatch against a hash table built now — independent of the case count.
    void visit(const ast::SwitchStmt& s) override {
        // Fold + validate every label BEFORE any codegen: non-constant / non-scalar / duplicate all
        // throw here (a compile-time error at the offending label's span).
        std::vector<std::vector<std::string>> keys(s.cases.size());
        fum::unordered_set<std::string> seen;
        for (std::size_t ci = 0; ci < s.cases.size(); ++ci)
            for (const auto& valExpr : s.cases[ci].values) {
                std::optional<std::string> key;
                try {
                    key = foldConstKey(*valExpr);
                } catch (const KiritoError& e) {   // a constant that errors while folding (`case 1/0`)
                    throw KiritoError(e.message(), valExpr->span);
                }
                if (!key)
                    throw KiritoError("a switch case label must be a constant scalar — a literal or an "
                                      "expression over literals (a variable or a call is not allowed)",
                                      valExpr->span);
                if (!seen.insert(*key).second)
                    throw KiritoError("duplicate switch case value", valExpr->span);
                keys[ci].push_back(std::move(*key));
            }
        compileExpr(*s.subject);
        std::size_t tblIdx = proto_.switches.size();
        proto_.switches.emplace_back();                // reserve the slot; the index is stable across nesting
        emit(Op::SwitchDispatch, static_cast<uint32_t>(tblIdx), s.span);  // pops subject, jumps to an arm
        SwitchTable table;
        std::vector<std::size_t> endJumps;
        for (std::size_t ci = 0; ci < s.cases.size(); ++ci) {
            uint32_t arm = here();
            for (auto& k : keys[ci]) table.targets[std::move(k)] = arm;
            compileBlock(s.cases[ci].body);
            endJumps.push_back(emit(Op::Jump));
        }
        table.defaultTarget = here();                  // a missed key runs the default arm (or falls to end)
        if (s.hasDefault) compileBlock(s.defaultBody);
        for (std::size_t j : endJumps) patch(j, here());
        proto_.switches[tblIdx] = std::move(table);
        emit(Op::ClearResult);
    }

    // `class Name [(Base)]:` — eagerly compile the class body (caching it, surfacing any error in it
    // at compile time); push the base; BuildClass runs the body in a child scope and builds the class.
    void visit(const ast::ClassStmt& s) override {
        protoForBody(vm_, s.body, /*isFunction=*/true);  // compile + cache the body (errors propagate)
        if (s.base) compileExpr(*s.base);
        proto_.classes.push_back(&s);
        emit(Op::BuildClass, static_cast<uint32_t>(proto_.classes.size() - 1), s.span);  // pushes the class
        emitStore(s.name, s.span);   // bind the class name in its slot (frame or env), like `var Name = ...`
        emit(Op::ClearResult);
    }

    // `try: ... catch [T as e]: ... finally: ...`. Exception unwinding uses a runtime block stack
    // (SetupBlock/PopBlock + the executor's outer catch); break/continue/return crossing this try run
    // the finally via the frame-cleanup machinery. The finally body is duplicated per exit path
    // (normal / matched-handler / no-match / handler-exception) — small and simple beats clever.
    void visit(const ast::TryStmt& s) override {
        bool hasFin = s.hasFinally;
        bool hasHand = !s.handlers.empty();
        // On the exception path a `finally` runs with the in-flight exception value sitting on the
        // operand stack (unwind pushes it there). If that finally body contains break/continue/return,
        // their operand-stack cleanup math assumes a clean level and would mislocate the exception —
        // corrupting the stack (a crash / infinite loop). So on the exception paths we park the
        // exception in a hidden local across the finally body and reload it just before Reraise, so the
        // finally always runs at the clean operand height. `$` can't appear in a user name.
        std::string excName = hasFin ? "$exc" + std::to_string(tryCounter_++) : std::string();
        if (hasFin) ensureHiddenSlot(excName);
        // The exception's SPAN needs parking across the finally body just as its value does: a nested
        // try/catch in that body unwinds too, overwriting the frame's "span currently being unwound",
        // and the Reraise below would then blame the inner (already handled) exception's line for the
        // outer one that is genuinely still in flight.
        // A `catch` type is an arbitrary expression, so an inlined call in it can unwind here as well.
        const bool mayRethrow = std::all_of(s.handlers.begin(), s.handlers.end(), [](const auto& h) { return h.type != nullptr; });
        uint32_t spanSlot = hasFin || (hasHand && mayRethrow) ? proto_.excSpanSlots++ : 0;
        auto emitFinally = [this, &s, hasFin] { if (hasFin) compileBlock(s.finallyBody); };
        // Run the finally on an EXCEPTION path: stash exc (top of stack) + its span -> finally ->
        // reload both.
        auto emitFinallyExc = [this, &s, hasFin, &excName, spanSlot] {
            if (!hasFin) return;
            emitStore(excName, s.span);
            emit(Op::SaveExcSpan, spanSlot, s.span);
            compileBlock(s.finallyBody);
            emit(Op::RestoreExcSpan, spanSlot, s.span);
            emitLoad(excName, s.span);
        };

        std::size_t finSetup = 0, exSetup = 0;
        if (hasFin) {  // outer block: catches exceptions in the body AND in handlers
            finSetup = emit(Op::SetupBlock, 0, s.span);
            frames_.push_back(CFrame{CFrame::Block, 0, {}, {}, emitFinally});
        }
        if (hasHand) {  // inner block: catches exceptions in the body, routes to the handlers
            exSetup = emit(Op::SetupBlock, 0, s.span);
            frames_.push_back(CFrame{CFrame::Block, 0, {}, {}, nullptr});
        }
        compileBlock(s.body);

        std::vector<std::size_t> endJumps;
        if (hasHand) { frames_.pop_back(); emit(Op::PopBlock); }  // body ok: drop the EXCEPT block
        if (hasFin) { frames_.pop_back(); emit(Op::PopBlock); emitFinally(); }  // run the normal-path finally
        endJumps.push_back(emit(Op::Jump));  // -> Lend

        if (hasHand) {
            patch(exSetup, here());  // Lhand: an exception unwound here, with the exception value on the stack
            if (mayRethrow) emit(Op::SaveExcSpan, spanSlot, s.span);
            if (hasFin) frames_.push_back(CFrame{CFrame::Block, 0, {}, {}, emitFinally});  // re-arm for handler bodies
            std::vector<std::size_t> toHandled;
            std::size_t pendingNext = SIZE_MAX;  // PopJumpIfFalse from the previous typed clause
            for (const auto& h : s.handlers) {
                if (pendingNext != SIZE_MAX) { patch(pendingNext, here()); pendingNext = SIZE_MAX; }
                if (h.type) {  // typed: match the exception against the class
                    emit(Op::Dup);
                    compileExpr(*h.type);
                    emit(Op::ExcMatch, 0, s.span);
                    pendingNext = emit(Op::PopJumpIfFalse, 0, s.span);
                }
                if (!h.name.empty()) emitStoreRebound(h.name, s.span);  // bind the exception
                else emit(Op::Pop);                              // or drop it
                compileBlock(h.body);
                toHandled.push_back(emit(Op::Jump));  // -> Lhandled
            }
            if (hasFin) frames_.pop_back();  // FINALLY frame no longer active beyond the handler bodies
            if (pendingNext != SIZE_MAX) patch(pendingNext, here());
            if (mayRethrow) {  // no handler matched: run finally (exc parked), re-throw
                emit(Op::RestoreExcSpan, spanSlot, s.span);
                if (hasFin) { emit(Op::PopBlock); emitFinallyExc(); }
                emitThrow(Op::Reraise, s.span);
            }
            uint32_t lhandled = here();
            for (std::size_t j : toHandled) patch(j, lhandled);
            if (hasFin) { emit(Op::PopBlock); emitFinally(); }  // a handler ran: run finally, continue
            endJumps.push_back(emit(Op::Jump));  // -> Lend
        }

        if (hasFin) {  // Lfin: an exception in a handler (or in a type expr) — finally (exc parked), re-throw
            patch(finSetup, here());
            emitFinallyExc();
            emitThrow(Op::Reraise, s.span);
        }
        for (std::size_t j : endJumps) patch(j, here());  // Lend
        // NB: unlike most statements, `try` does NOT clear the result — it carries the value of the
        // last expression in the executed body/handler, so the REPL echoes it.
    }

    // `with CTX as NAME:` — call CTX._enter_() (bound to NAME), run the body, and ALWAYS call
    // CTX._exit_() (on normal completion, break/continue/return, or exception). The manager is held in
    // a hidden local so the exit can reach it on every path, including after the stack is unwound.
    void visit(const ast::WithStmt& s) override {
        compileExpr(*s.context);
        std::string mgr = "$with" + std::to_string(withCounter_++);  // '$' can't appear in a user name
        ensureHiddenSlot(mgr);  // slot it inside a function scope (never captured); name-based elsewhere
        emitStore(mgr, s.span);
        emitLoad(mgr, s.span);
        emit(Op::GetAttr, addName("_enter_"), s.span);
        emitCall0(s.span);
        if (!s.name.empty()) emitStoreRebound(s.name, s.span);
        else emit(Op::Pop);
        auto emitExit = [this, mgr, span = s.span] {
            emitLoad(mgr, span);
            emit(Op::GetAttr, addName("_exit_"), span);
            emitCall0(span);
            emit(Op::Pop);  // discard the _exit_ return value
        };
        std::size_t setup = emit(Op::SetupBlock, 0, s.span);
        frames_.push_back(CFrame{CFrame::Block, 0, {}, {}, emitExit});
        compileBlock(s.body);
        frames_.pop_back();
        emit(Op::PopBlock);
        emitExit();  // normal-path exit
        std::size_t endJump = emit(Op::Jump);
        patch(setup, here());  // exception path: exit then re-throw
        emitExit();
        emitThrow(Op::Reraise, s.span);
        patch(endJump, here());
        emit(Op::ClearResult);
    }

    // --- expressions ---
    void visit(const ast::LiteralExpr& e) override {
        if (std::holds_alternative<int64_t>(e.value))
            emit(Op::LoadConst, addConst(vm_.makeInt(std::get<int64_t>(e.value))));
        else if (std::holds_alternative<double>(e.value))
            emit(Op::LoadConst, addConst(vm_.makeFloat(std::get<double>(e.value))));
        else if (std::holds_alternative<bool>(e.value))
            emit(Op::LoadConst, addConst(vm_.makeBool(std::get<bool>(e.value))));
        else if (std::holds_alternative<std::string>(e.value))
            emit(Op::LoadConst, addConst(vm_.makeString(std::get<std::string>(e.value))));
        else if (std::holds_alternative<ast::EllipsisTag>(e.value))
            emit(Op::LoadConst, addConst(vm_.ellipsis()));   // `...` -> the Ellipsis singleton
        else
            emit(Op::LoadNone);
    }

    void visit(const ast::NameExpr& e) override {
        // Inside an inlined body a param name resolves to its arg slot, overriding the resolver's stale
        // (body-as-nested-scope) annotation — this is the hygiene boundary: the body sees ONLY its
        // params (here) and globals (below), never caller locals.
        if (inlineRebind_)
            for (const auto& b : *inlineRebind_)
                if (b.name == e.name) {
                    if (b.capture) emit(Op::LoadVar, addEnvVarRaw(b.capDepth, b.capIndex, b.name), e.span);
                    else emitLoad(b.hidden, e.span);  // a parameter: its once-evaluated argument binding
                    return;
                }
        if (e.builtinSlot >= 0) emit(Op::LoadGlobal, static_cast<uint32_t>(e.builtinSlot), e.span);
        else if (e.envIndex >= 0) emit(Op::LoadVar, addEnvVar(e), e.span);
        else emitLoad(e.name, e.span);
    }

    void visit(const ast::UnaryExpr& e) override {
        if (tryEmitFolded(e)) return;
        compileExpr(*e.operand);
        emit(Op::UnaryOp, static_cast<uint32_t>(e.op), e.span);
    }

    void visit(const ast::BinaryExpr& e) override {
        if (tryEmitFolded(e)) return;
        compileExpr(*e.lhs);
        compileExpr(*e.rhs);
        emit(Op::BinaryOp, static_cast<uint32_t>(e.op), e.span);
    }

    void visit(const ast::LogicalExpr& e) override {
        if (tryEmitFolded(e)) return;
        compileExpr(*e.lhs);
        std::size_t shortcut = emit(e.isAnd ? Op::JumpIfFalseOrPop : Op::JumpIfTrueOrPop, 0, e.span);
        compileExpr(*e.rhs);
        patch(shortcut, here());
    }

    void visit(const ast::ConditionalExpr& e) override {
        compileExpr(*e.cond);
        std::size_t toElse = emit(Op::PopJumpIfFalse, 0, e.span);
        compileExpr(*e.then);
        std::size_t toEnd = emit(Op::Jump);
        patch(toElse, here());
        compileExpr(*e.orelse);
        patch(toEnd, here());
    }

    void visit(const ast::FunctionExpr& e) override {
        // An InlineFunction reached here is being materialized as a first-class VALUE (passed, returned,
        // stored, or bound as a method) — which it cannot be. A directly-called literal / const-bound
        // local never reaches this point (it is spliced by emitInlinedCall / skipped in visit(VarDecl)).
        // --no-inline demotes InlineFunction to a plain Function, so this ban lifts with it.
        if (e.mustInline && vm_.inliningEnabled() && !allowInlineFnValue_) {
            if (classScope_)
                throw KiritoError("InlineFunction cannot be a class method (dispatch is dynamic) — use Function",
                                  e.span);
            throw KiritoError("an InlineFunction literal cannot be used as a value (it must be called directly, "
                              "or bound with `var f = InlineFunction(...)` to a name that is never bound again) — "
                              "use Function for a first-class function value", e.span);
        }
        proto_.funcs.push_back(&e);
        emit(Op::MakeFunction, static_cast<uint32_t>(proto_.funcs.size() - 1), e.span);
    }

    void visit(const ast::CallExpr& e) override {
        // Inline a capture-free single-return lambda called directly (literal) or by an immutable
        // const-fn name (v1): no call frame, identical result. Candidacy excludes named/starred args.
        {
            const ast::FunctionExpr* fn = nullptr;
            std::vector<const ast::NameExpr*> caps;
            if (const ast::Expr* body = inlineBodyIfCandidate(e, fn, caps)) { emitInlinedCall(e, *fn, *body, caps); return; }
            // The InlineFunction guarantee: a must-inline callee that DIDN'T take the single-expression
            // path above must inline via the multi-statement path, or it is a loud compile error (never a
            // silent fallback to a normal call). --no-inline demotes InlineFunction first, so skips this.
            if (vm_.inliningEnabled())
                if (const ast::FunctionExpr* mfn = mustInlineCallee(e)) {
                    std::vector<const ast::NameExpr*> mcaps;
                    NameSet bodyLocals;
                    if (multiInlineCandidate(e, *mfn, mcaps, bodyLocals)) {
                        emitInlinedMultiCall(e, *mfn, mcaps, bodyLocals);
                        return;
                    }
                    throwInlineFailure(e, *mfn);
                }
        }
        if (tryEmitKeyedReduction(e)) return;
        // A positional argument after a keyword argument is a (catchable) run-time error, like the old
        // evaluator: the callee and the arguments up to and including the offending one are evaluated,
        // then it throws. Detect it here and compile that throw instead of a normal call.
        {
            bool sawNamed = false;
            for (std::size_t i = 0; i < e.args.size(); ++i) {
                if (!e.args[i].name.empty()) { sawNamed = true; continue; }
                if (sawNamed) {
                    compileExpr(*e.callee);
                    for (std::size_t j = 0; j <= i; ++j) compileExpr(*e.args[j].value);
                    emit(Op::LoadConst,
                         addConst(vm_.makeString("positional argument follows keyword argument")));
                    emitThrow(Op::Throw, e.span);
                    return;
                }
            }
        }
        CallSpec spec;
        for (const auto& arg : e.args) {
            if (arg.name.empty()) ++spec.positional;
            else spec.names.push_back(arg.name);
        }
        // Fused method call: `obj.method(args)` compiles to one CallMethod (receiver + args on the
        // stack) instead of GetAttr (which allocates a bound method) followed by Call. Semantically
        // identical — CallMethod's runtime handler falls back to the exact GetAttr+Call path for every
        // case it can't fast-path (see applyMethodCall).
        if (const auto* mem = dynamic_cast<const ast::MemberExpr*>(e.callee.get())) {
            compileExpr(*mem->object);            // push the receiver (callee slot)
            for (const auto& arg : e.args)
                if (arg.name.empty()) compileExpr(*arg.value);
            for (const auto& arg : e.args)
                if (!arg.name.empty()) compileExpr(*arg.value);
            MethodCallSpec mspec;
            mspec.nameIndex = addName(mem->name);
            mspec.call = std::move(spec);
            proto_.methodCalls.push_back(std::move(mspec));
            emit(Op::CallMethod, static_cast<uint32_t>(proto_.methodCalls.size() - 1), e.span);
            return;
        }
        compileExpr(*e.callee);
        for (const auto& arg : e.args)            // positional values, in source order
            if (arg.name.empty()) compileExpr(*arg.value);
        for (const auto& arg : e.args)            // then keyword values, in CallSpec.names order
            if (!arg.name.empty()) compileExpr(*arg.value);
        proto_.calls.push_back(std::move(spec));
        emit(Op::Call, static_cast<uint32_t>(proto_.calls.size() - 1), e.span);
    }

    void visit(const ast::MemberExpr& e) override {
        compileExpr(*e.object);
        emit(Op::GetAttr, addName(e.name), e.span);
    }

    void visit(const ast::IndexExpr& e) override {
        compileExpr(*e.object);
        for (const auto& ix : e.indices) compileExpr(*ix);
        emit(Op::GetItem, static_cast<uint32_t>(e.indices.size()), e.span);
    }

    void visit(const ast::SliceExpr& e) override {
        // A slice LITERAL (null object) is a subscript key -> build a Slice value (MakeSlice); a real
        // single-axis `obj[a:b:c]` keeps the existing GetSlice dispatch.
        if (e.object) compileExpr(*e.object);
        if (e.start) compileExpr(*e.start); else emit(Op::LoadNone);
        if (e.stop) compileExpr(*e.stop); else emit(Op::LoadNone);
        if (e.step) compileExpr(*e.step); else emit(Op::LoadNone);
        emit(e.object ? Op::GetSlice : Op::MakeSlice, 0, e.span);
    }

    void visit(const ast::ListLiteral& e) override {
        for (const auto& el : e.elems) compileExpr(*el);
        emit(Op::BuildList, static_cast<uint32_t>(e.elems.size()), e.span);
    }

    void visit(const ast::SetLiteral& e) override {
        for (const auto& el : e.elems) compileExpr(*el);
        emit(Op::BuildSet, static_cast<uint32_t>(e.elems.size()), e.span);
    }

    void visit(const ast::DictLiteral& e) override {
        for (const auto& [k, v] : e.entries) { compileExpr(*k); compileExpr(*v); }
        emit(Op::BuildDict, static_cast<uint32_t>(e.entries.size()), e.span);
    }

    void visit(const ast::TupleExpr& e) override {
        for (const auto& el : e.elems)
            if (el->exprKind() == ast::ExprKind::Star)
                throw KiritoError("starred expression is only valid as an assignment target", el->span);
        for (const auto& el : e.elems) compileExpr(*el);
        emit(Op::BuildPack, static_cast<uint32_t>(e.elems.size()), e.span);
    }

    void visit(const ast::StarExpr& e) override {
        throw KiritoError("starred expression is only valid as an assignment target", e.span);
    }

    void visit(const ast::FStringExpr& e) override {
        for (const auto& part : e.parts) {
            if (!part.isExpr) {
                emit(Op::LoadConst, addConst(vm_.makeString(part.literal)));
            } else {
                compileExpr(*part.expr);
                emit(Op::FormatValue, addFormatSpec(part.spec), e.span);
            }
        }
        emit(Op::BuildString, static_cast<uint32_t>(e.parts.size()), e.span);
    }

    // The control-flow nesting stack. A Loop frame collects break/continue jumps to patch; a Block
    // frame is a runtime exception block (try/with) whose `cleanup` (a finally body, or a `with`'s
    // _exit_ call) must run when control leaves it normally OR via break/continue/return. break and
    // continue and return therefore "unwind" the frames between them and their target, emitting each
    // crossed Block frame's PopBlock + inline cleanup.
    struct CFrame {
        enum Kind { Loop, Block } kind;
        int unwind = 0;                              // Loop: operand slots to pop on break (for-cursor)
        std::vector<std::size_t> breaks, continues;  // Loop: jump sites to patch
        std::function<void()> cleanup;               // Block: emit the inline cleanup (empty for a bare except block)
    };

    std::size_t innermostLoop() {  // index of the nearest enclosing Loop frame (parser rejects break/continue outside one)
        for (std::size_t i = frames_.size(); i-- > 0;)
            if (frames_[i].kind == CFrame::Loop) return i;
        throw KiritoError("'break'/'continue' outside a loop");
    }

    // Emit PopBlock + inline cleanup for every frame above index `keep`, innermost first. Each frame is
    // removed before its own cleanup is emitted (so a cleanup that itself returns/breaks targets only
    // the still-active outer frames), then all are restored — leaving frames_ unchanged for sibling code.
    // `popLoopCursors` also drops the cursor of every crossed `for`, for a jump that leaves those loops.
    void unwindFramesAbove(std::size_t keep, bool popLoopCursors = false) {
        std::vector<CFrame> saved;
        while (frames_.size() > keep) {
            CFrame f = std::move(frames_.back());
            frames_.pop_back();
            if (f.kind == CFrame::Block) {
                emit(Op::PopBlock);
                if (f.cleanup) f.cleanup();
            } else if (popLoopCursors) {
                for (int i = 0; i < f.unwind; ++i) emit(Op::Pop);
            }
            saved.push_back(std::move(f));
        }
        for (auto it = saved.rbegin(); it != saved.rend(); ++it) frames_.push_back(std::move(*it));
    }

    KiritoVM& vm_;
    Proto& proto_;
    std::vector<CFrame> frames_;
    int withCounter_ = 0;  // unique hidden-local index per `with` (holds the context manager)
    int tryCounter_ = 0;   // unique hidden-local index per `try` (parks the in-flight exception)
    int retCounter_ = 0;   // unique hidden-local index per value-parking `return` crossing a cleanup
    int depth_ = 0;
    bool slotsEnabled_ = false;                      // true only when compiling a true function body
    bool classScope_ = false;                        // true only when compiling a class body (isFunction, no fnDef):
                                                     // an InlineFunction bound here is a method -> banned (dynamic dispatch)
    bool allowInlineFnValue_ = false;                // set while compiling the init of `var f = InlineFunction(...)`:
                                                     // that ONE materialization is legal (f is a normal closure that
                                                     // also inlines same-scope direct calls); the value-use ban stays
                                                     // for a bare literal passed/returned/stored/as a method.
    // `var f = InlineFunction(...)` (const, never rebound): recorded regardless of single-return inline
    // eligibility, so a call that cannot inline is a loud must-inline error and a value-use is banned.
    ConstFnTable constMustInlineDefs_;
    fum::unordered_map<std::string, uint32_t> slotOf_;  // slotted local name -> frame slot index
    uint32_t nextSlot_ = 0;                          // next free slot (becomes proto_.localCount)
    fum::unordered_map<std::string, uint32_t> constDedup_;  // scalar const key -> consts index
};

// Compile a body/expression once and cache its Proto on the VM (keyed by the AST node's address). The
// shared skeleton — cache check, root-while-compiling, materialise, pin constants, store — lives in
// protoForImpl; the two public entries differ only in which compile step they run. The compiler
// handles every node, so this never fails to produce a Proto — a genuine program error (a deep nest,
// an invalid assignment target, ...) propagates out as a KiritoError, exactly as the parser's do.
template <typename CompileStep>
inline const Proto* protoForImpl(KiritoVM& vm, const void* key, CompileStep&& step) {
    if (vm.protoTried(key)) return vm.protoGet(key);
    RootScope rs(vm);  // roots the constants the compiler materialises until they are pinned
    auto p = std::make_unique<Proto>();
    Compiler c(vm, *p);
    step(c);
    for (Handle h : p->consts) vm.pinConst(h);  // survive past rs; live for the VM's lifetime
    const Proto* result = p.get();
    vm.protoPut(key, std::move(p));
    return result;
}

inline const Proto* protoForBody(KiritoVM& vm, const ast::Block& body, bool isFunction,
                                 const ast::FunctionExpr* fnDef) {
    // Fast path: a function's Proto is cached on its AST node, so a call skips the protoCache_ hashmap
    // probe (A3). The cache still owns the Proto; this pointer is only ever set to a cache-owned Proto.
    if (fnDef && fnDef->compiledProto) return fnDef->compiledProto;
    const Proto* p = protoForImpl(vm, &body, [&](Compiler& c) { c.compile(body, isFunction, fnDef); });
    if (fnDef) fnDef->compiledProto = p;
    return p;
}

// Compile a single expression (e.g. a parameter default) to its own Proto, cached by the expr's
// address. The Proto evaluates the expression and returns its value.
inline const Proto* protoForExpr(KiritoVM& vm, const ast::Expr& e) {
    return protoForImpl(vm, &e, [&](Compiler& c) { c.compileSingleExpr(e); });
}

}  // namespace kirito

#endif
