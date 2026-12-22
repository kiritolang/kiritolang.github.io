#ifndef KIRITO_BYTECODE_VM_HPP
#define KIRITO_BYTECODE_VM_HPP

#include <cassert>
#include <exception>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "bytecode.hpp"
#include "class_value.hpp"
#include "collections.hpp"
#include "compiler.hpp"
#include "environment.hpp"
#include "function.hpp"
#include "object.hpp"
#include "vm.hpp"

// The bytecode execution engine (Kirito's sole engine). Included by the umbrella AFTER runtime.hpp,
// because it dispatches through the shared operation helpers (applyCall / applyBinaryOp / applyUnaryOp
// / evalMemberGet / checkPrivateAccess) and value methods (iterate / setItem / ...) that runtime.hpp
// defines. It owns no semantics of its own — only the stack-machine control structure.

namespace kirito {

// An internal iteration cursor: either the eagerly-materialised items of a for-loop's iterable plus a
// position, OR a lazy pull-based source (a stream) that produces one item per step. It lives only on a
// frame's operand stack (so the GC traces its items via children()) between GetIter and the loop's
// end; it is never visible to Kirito code. kind() is a sentinel.
class IterCursor : public Object {
public:
    std::vector<Handle> items;
    std::size_t idx = 0;
    std::unique_ptr<LazyIterator> lazy;   // set for a stream: pull one item per step (items unused)
    Handle source{};                      // the lazily-consumed iterable — kept rooted so its buffer/
                                          // stream survives the whole loop (the LazyIterator re-derefs it)
    ValueKind kind() const override { return ValueKind::None; }  // internal; never exposed to user code
    std::string typeName() const override { return "iterator"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<iterator>"; }
    bool equals(const ObjectArena&, const Object& o) const override { return this == &o; }
    void children(std::vector<Handle>& out) const override {
        out.insert(out.end(), items.begin(), items.end());
        if (lazy) {
            out.push_back(source);
            lazy->roots(out);   // (F2) a combinator iterator (map/filter/zip/enumerate) holds a function
                                // and materialized source elements that are NOT children of `source`;
                                // trace them so a GC mid-loop can't sweep them.
        }
    }
    // A lazy cursor buffers young source elements in a plain C++ vector (no write barrier). It also
    // promotes to old mid-loop (a long/allocating body outlives a minor), after which a minor would only
    // reach it via the remembered set — which it is never in. So it must be re-traced from its stack root
    // every minor; see KiritoVM::minorCollect.
    bool gcNeedsRootRescan() const override { return lazy != nullptr; }
};

// Executes one Proto frame against a scope. The operand stack is a single C++ vector whose first
// three slots hold the frame's scope / last-expression result / owning class (for private + _super_),
// with the working operand stack above them; the whole vector is registered as a GC root region so
// every live value is traced. One frame == one BytecodeVM instance, created and destroyed on the
// stack; a nested call spins up its own. Non-movable so the registered &stack_ never dangles.

// The result of an Integer operation the VM's fast path does without the general dispatch, or None when the general
// path must run (another operator, a zero divisor, INT64_MIN // -1: it reports the error).
struct IntegerOpResult {
    enum Kind { None, Int, Bool } kind;
    int64_t value;
};
[[gnu::noinline]] inline IntegerOpResult integerOpOutOfLine(BinOp op, int64_t x, int64_t y) {
    switch (op) {
        case BinOp::Eq: return {IntegerOpResult::Bool, x == y};
        case BinOp::Ne: return {IntegerOpResult::Bool, x != y};
        case BinOp::Mod: return y == 0 ? IntegerOpResult{IntegerOpResult::None, 0}
                                       : IntegerOpResult{IntegerOpResult::Int, floorMod(x, y)};
        case BinOp::FloorDiv:
            if (y == 0 || (x == INT64_MIN && y == -1)) return {IntegerOpResult::None, 0};
            return {IntegerOpResult::Int, checkedFloorDiv(x, y)};
        default: return {IntegerOpResult::None, 0};
    }
}

class BytecodeVM {
public:
    BytecodeVM(KiritoVM& vm, Handle scope, Handle ownerClass, bool hasOwner,
               std::string frameLabel = "<module>")
        : vm_(vm), stack_(vm.acquireStack()), hasOwner_(hasOwner), frameLabel_(std::move(frameLabel)) {
        // stack_ is a cleared, capacity-retaining buffer borrowed from the VM's pool (no per-call malloc
        // after warm-up); returned on destruction. &stack_ (this member's address) is stable for the
        // frame's lifetime, so registering it as an aux GC root is unaffected by the buffer reuse.
        stack_.push_back(scope);                              // kScope
        stack_.push_back(vm.none());                          // kResult
        stack_.push_back(hasOwner ? ownerClass : vm.none());  // kOwner
        vm_.pushAuxRoots(&stack_);
    }
    ~BytecodeVM() { vm_.popAuxRoots(); vm_.releaseStack(std::move(stack_)); }
    BytecodeVM(const BytecodeVM&) = delete;
    BytecodeVM& operator=(const BytecodeVM&) = delete;

    Handle run(const Proto& proto, std::span<const Handle> paramValues = {}) {
        excSpans_.assign(proto.excSpanSlots, InFlight{});
        cleanupResume_.assign(proto.cleanupRoutines, 0);
        for (uint32_t i = 0; i < proto.localCount; ++i) push(vm_.undefined());  // reserve frame slots
        // Place each non-captured parameter's argument value straight into its frame slot, so a param
        // read is a direct slot access (no scope-chain name walk / unwritten-slot fallback). Captured
        // params (paramSlots[i] < 0) are left to the scope env, where the closure can reach them.
        for (std::size_t i = 0; i < proto.paramSlots.size() && i < paramValues.size(); ++i)
            if (proto.paramSlots[i] >= 0) setLocal(static_cast<uint32_t>(proto.paramSlots[i]), paramValues[i]);
        // Pre-declare this function's captured-local env slots, immediately after the parameters that
        // callFull already defined (so their fixed indices are P, P+1, ...). A closure reaches them by
        // LoadVar(depth, index); the local's own `var` overwrites the placeholder in place. Empty for
        // module/class bodies (a module's slots are pre-declared by the resolver into the live scope).
        if (!proto.envSlots.empty()) {
            EnvValue& env = static_cast<EnvValue&>(vm_.arena().deref(scope()));
            for (const auto& name : proto.envSlots) env.define(vm_.arena(), name, vm_.undefined());
        }
        const std::vector<Instr>& code = proto.code;
        std::size_t ip = 0;
        while (true) {
          try {
            while (ip < code.size()) {
            const Instr& in = code[ip++];
            switch (in.op) {
                case Op::LoadConst: { push(proto.consts[in.a]); } break;
                case Op::LoadUndefined: { push(Handle{}); } break;
                case Op::LoadNone: { push(vm_.none()); } break;
                case Op::LoadResult: { push(result()); } break;
                case Op::SetResult: { setResult(pop()); } break;
                case Op::ClearResult: { setResult(vm_.none()); } break;
                case Op::Pop: { pop(); } break;
                case Op::Dup: { push(peek(0)); } break;

                case Op::LoadName: {
                    auto found = envLookup(vm_.arena(), scope(), proto.names[in.a]);
                    if (!found || *found == vm_.undefined())   // undefined: its `var` has not run yet (see LoadVar)
                        throw KiritoError("name '" + proto.names[in.a] + "' is not defined", in.span);
                    push(*found);
                } break;
                case Op::LoadGlobal: { push(vm_.globalSlot(in.a)); } break;  // O(1): no scope-chain walk
                case Op::LoadVar: {  // O(1): walk `depth` parents, read slot `index` — no name lookup
                    const EnvVarRef& ref = proto.envVars[in.a];
                    EnvValue& e = envAtDepth(ref.depth);
                    // The slot is exact by construction, EXCEPT when a closure is placed on a scope
                    // chain shorter/emptier than it was compiled for — a spawned nested function whose
                    // enclosing locals do NOT cross to the worker gets empty stand-in scopes, so the
                    // enclosing slot is out of range. That is a clean "not defined", not a wrong read.
                    if (ref.index >= e.size())
                        throw KiritoError("name '" + ref.name + "' is not defined", in.span);
                    assert(e.nameAt(ref.index) == ref.name);  // otherwise the (depth,index) is exact
                    Handle h = e.at(ref.index);
                    if (h == vm_.undefined())  // declared but not yet assigned (its `var` hasn't run): strict
                        throw KiritoError("name '" + ref.name + "' is not defined", in.span);
                    push(h);
                } break;
                case Op::AssignVar: {  // O(1) rebind of the (depth, index) env slot — no name lookup
                    Handle v = pop();
                    const EnvVarRef& ref = proto.envVars[in.a];
                    EnvValue& e = envAtDepth(ref.depth);
                    if (ref.index >= e.size())   // an enclosing slot that did not cross (see LoadVar)
                        throw KiritoError("name '" + ref.name + "' is not defined", in.span);
                    assert(e.nameAt(ref.index) == ref.name);
                    if (e.at(ref.index) == vm_.undefined())  // rebinding before the var executed
                        throw KiritoError("name '" + ref.name + "' is not defined", in.span);
                    e.setAt(vm_.arena(), ref.index, v);
                } break;
                case Op::StoreName: {
                    Handle v = pop();
                    static_cast<EnvValue&>(vm_.arena().deref(scope())).define(vm_.arena(), proto.names[in.a], v);
                } break;
                case Op::AssignName: {
                    Handle v = pop();
                    if (!envAssign(vm_.arena(), scope(), proto.names[in.a], v))
                        throw KiritoError("name '" + proto.names[in.a] + "' is not defined", in.span);
                } break;

                case Op::LoadLocal: {  // O(1): direct frame slot, no name lookup
                    Handle h = getLocal(in.a);
                    if (h == vm_.undefined())  // read before assignment: strict, no name walk
                        throw KiritoError("name '" + proto.localNames[in.a] + "' is not defined", in.span);
                    push(h);
                } break;
                case Op::StoreLocal: { setLocal(in.a, pop()); } break;
                case Op::ClearLocal: { setLocal(in.a, vm_.undefined()); } break;  // reset an inlined body-local
                case Op::AssignLocal: {  // O(1): direct frame slot, no name lookup
                    Handle v = pop();
                    if (getLocal(in.a) == vm_.undefined())  // rebinding before the var executed: strict
                        throw KiritoError("name '" + proto.localNames[in.a] + "' is not defined", in.span);
                    setLocal(in.a, v);
                } break;

                case Op::UnaryOp: {
                    Handle operand = peek(0);
                    Handle r = located(in.span, [&] { return applyUnaryOp(vm_, static_cast<UnOp>(in.a), operand); });
                    pop();
                    push(r);
                } break;
                case Op::BinaryOp: {
                    Handle lhs = peek(1), rhs = peek(0);  // operands stay rooted on the stack while we operate
                    const BinOp bop = static_cast<BinOp>(in.a);
                    // Inline fast path for the hot, semantics-trivial cases only: Int⊕Int and Float⊕Float
                    // for + - * and the four ordering comparisons, plus Int == != // % out of line. Every other case
                    // (/, **, a failing // or %, mixed Int/Float, BigInt/Complex/String/List, user dunders) delegates to the general
                    // applyBinaryOp verbatim, so promotion/rounding/error semantics are never duplicated.
                    // Operands are read before any makeX allocation, so the derefs can't be invalidated.
                    Handle r;
                    bool fast = false;
                    const Object& la = vm_.arena().deref(lhs);
                    const Object& rb = vm_.arena().deref(rhs);
                    if (la.kind() == ValueKind::Integer && rb.kind() == ValueKind::Integer) {
                        int64_t x = static_cast<const IntVal&>(la).value();
                        int64_t y = static_cast<const IntVal&>(rb).value();
                        fast = true;
                        switch (bop) {
                            // On overflow the fast path steps aside: the general path below throws the same
                            // error (checkedAdd & co.) with this instruction's source position attached.
                            case BinOp::Add: { int64_t v; fast = !__builtin_add_overflow(x, y, &v); if (fast) r = vm_.makeInt(v); } break;
                            case BinOp::Sub: { int64_t v; fast = !__builtin_sub_overflow(x, y, &v); if (fast) r = vm_.makeInt(v); } break;
                            case BinOp::Mul: { int64_t v; fast = !__builtin_mul_overflow(x, y, &v); if (fast) r = vm_.makeInt(v); } break;
                            case BinOp::Lt:  r = vm_.makeBool(x < y);  break;
                            case BinOp::Le:  r = vm_.makeBool(x <= y); break;
                            case BinOp::Gt:  r = vm_.makeBool(x > y);  break;
                            case BinOp::Ge:  r = vm_.makeBool(x >= y); break;
                            default: fast = false; break;
                        }
                    } else if (la.kind() == ValueKind::Float && rb.kind() == ValueKind::Float) {
                        double x = static_cast<const FloatVal&>(la).value();
                        double y = static_cast<const FloatVal&>(rb).value();
                        fast = true;
                        switch (bop) {
                            case BinOp::Add: r = vm_.makeFloat(x + y); break;
                            case BinOp::Sub: r = vm_.makeFloat(x - y); break;
                            case BinOp::Mul: r = vm_.makeFloat(x * y); break;
                            case BinOp::Lt:  r = vm_.makeBool(x < y);  break;   // IEEE (NaN -> false), matches numericCompare
                            case BinOp::Le:  r = vm_.makeBool(x <= y); break;
                            case BinOp::Gt:  r = vm_.makeBool(x > y);  break;
                            case BinOp::Ge:  r = vm_.makeBool(x >= y); break;
                            default: fast = false; break;
                        }
                    }
                    // Integer == != // % out of line, after the cases above: the tight code of those stays as it was.
                    if (!fast && la.kind() == ValueKind::Integer && rb.kind() == ValueKind::Integer) [[unlikely]] {
                        const IntegerOpResult e = integerOpOutOfLine(bop, static_cast<const IntVal&>(la).value(),
                                                                     static_cast<const IntVal&>(rb).value());
                        fast = e.kind != IntegerOpResult::None;
                        if (e.kind == IntegerOpResult::Int) r = vm_.makeInt(e.value);
                        else if (e.kind == IntegerOpResult::Bool) r = vm_.makeBool(e.value != 0);
                    }
                    if (!fast) r = located(in.span, [&] { return applyBinaryOp(vm_, bop, lhs, rhs); });
                    pop(); pop();
                    push(r);
                } break;

                case Op::Jump: { ip = in.a; } break;
                // truthy() may throw (a user _bool_ returning a non-Bool); wrap in located() so the
                // if/while condition error carries its real line:col instead of 0:0 (A05-4).
                case Op::PopJumpIfFalse: { Handle v = pop(); if (!located(in.span, [&]{ return vm_.arena().deref(v).truthy(); })) ip = in.a; } break;
                case Op::PopJumpIfTrue: { Handle v = pop(); if (located(in.span, [&]{ return vm_.arena().deref(v).truthy(); })) ip = in.a; } break;
                case Op::JumpIfFalseOrPop: {
                    if (!located(in.span, [&]{ return vm_.arena().deref(peek(0)).truthy(); })) ip = in.a; else pop();
                } break;
                case Op::JumpIfTrueOrPop: {
                    if (located(in.span, [&]{ return vm_.arena().deref(peek(0)).truthy(); })) ip = in.a; else pop();
                } break;

                case Op::CheckAnnotation: {
                    // Enforce a param/return annotation inside an inlined InlineFunction body, reusing the
                    // SAME predicate + wording KiFunction::callFull uses for a normal call (SSOT).
                    const AnnotationCheck& chk = proto.annotationChecks[in.a];
                    Handle v = peek(0);   // the value under test stays on the stack (bound param / result)
                    // located: an unknown type name throws from inside the predicate, at this call site
                    if (!located(in.span, [&] { return annotationSatisfied(vm_, v, chk.ann); })) {
                        std::string mustBe = chk.ann.size() == 1 ? chk.ann[0] : "one of " + renderAnnotation(chk.ann);
                        std::string got = vm_.arena().deref(v).typeName();
                        if (chk.isReturn)
                            throw KiritoError("function must return " + mustBe + ", got " + got, in.span);
                        throw KiritoError("argument '" + chk.name + "' must be " + mustBe + ", got " + got, in.span);
                    }
                } break;
                case Op::Call: {
                    const CallSpec& spec = proto.calls[in.a];
                    std::size_t total = spec.positional + spec.names.size();
                    std::size_t base = stack_.size() - total;   // first argument slot
                    Handle callee = stack_[base - 1];            // sits just below the arguments
                    std::span<const Handle> pos(stack_.data() + base, spec.positional);
                    std::vector<NamedArg> named;
                    named.reserve(spec.names.size());
                    for (std::size_t i = 0; i < spec.names.size(); ++i)
                        named.push_back({spec.names[i], stack_[base + spec.positional + i]});
                    Handle r = located(in.span, [&] { return applyCall(vm_, callee, pos, named); });
                    stack_.resize(base - 1);                     // pop callee + all arguments
                    push(r);
                } break;
                case Op::CallMethod: {
                    const MethodCallSpec& mspec = proto.methodCalls[in.a];
                    const CallSpec& spec = mspec.call;
                    const std::string& mname = proto.names[mspec.nameIndex];
                    std::size_t total = spec.positional + spec.names.size();
                    std::size_t base = stack_.size() - total;
                    Handle recv = stack_[base - 1];              // receiver sits below the arguments
                    std::span<const Handle> pos(stack_.data() + base, spec.positional);
                    std::vector<NamedArg> named;
                    named.reserve(spec.names.size());
                    for (std::size_t i = 0; i < spec.names.size(); ++i)
                        named.push_back({spec.names[i], stack_[base + spec.positional + i]});
                    Handle r = located(in.span, [&] {
                        return applyMethodCall(vm_, recv, mname, pos, named, ownerClass(), hasOwner_, in.span);
                    });
                    stack_.resize(base - 1);                     // pop receiver + all arguments
                    push(r);
                } break;
                case Op::MakeFunction: {
                    auto fn = std::make_unique<KiFunction>(proto.funcs[in.a], scope());
                    fn->sourceFile = vm_.currentChunkFile();
                    fn->moduleName = vm_.currentModuleName();  // qualify classes it defines to this module
                    // A function literal created INSIDE a method body inherits that method's owner
                    // class, so a nested closure/callback may touch `self._private` and resolve
                    // `self._super_()` — code lexically inside a method IS within that method
                    // (A09-1/A09-2). Only ever GRANTS the access the privacy contract already promises.
                    // Safe against the "never stamp a shared function object" rule (BuildClass above):
                    // this KiFunction is freshly allocated on every execution, not shared.
                    if (hasOwner_) { fn->ownerClass = ownerClass(); fn->hasOwner = true; }
                    push(vm_.alloc(std::move(fn)));
                } break;
                case Op::BuildClass: {
                    const ast::ClassStmt& cs = *proto.classes[in.a];
                    RootScope rs(vm_);
                    Handle base{};
                    bool hasBase = cs.base != nullptr;
                    if (hasBase) {
                        base = rs.add(pop());                  // base pushed just before BuildClass
                        Object& baseObj = vm_.arena().deref(base);
                        if (baseObj.kind() != ValueKind::Class)  // a non-class base would be a bad downcast (UB) later
                            throw KiritoError("base class must be a class, got " + baseObj.typeName(), cs.span);
                    }
                    Handle classScope = rs.add(vm_.newScope(scope()));  // run the class body in a child scope
                    const Proto* body = protoForBody(vm_, cs.body, /*isFunction=*/true);  // compiled+cached already
                    { BytecodeVM sub(vm_, classScope, vm_.none(), false, cs.name); sub.run(*body); }  // a traceback names the class
                    auto cls = std::make_unique<ClassValue>();
                    // Qualify the class by its defining module: `module:Class`. A class defined in the
                    // main script / REPL / frozen stdlib (module name "") keeps its bare declared name.
                    // The *binding* stays bare (the compiler still binds `cs.name` in scope), so you
                    // still refer to it as `Class`; only the class object's identity name is qualified,
                    // which is what makes same-named classes in different modules distinct to isinstance
                    // / typed catch / (de)serialization. See classBareName / typeMatches.
                    cls->name = vm_.currentModuleName().empty() ? cs.name
                                                                : vm_.currentModuleName() + ":" + cs.name;
                    cls->base = base;
                    cls->hasBase = hasBase;
                    cls->def = &cs;               // the AST (verbatim source + body) for serialization
                    cls->closure = classScope;    // the scope its free variables resolve against
                    {   // the names the body defined are the members, read live from the class scope
                        const auto& classEnv = static_cast<const EnvValue&>(vm_.arena().deref(classScope));
                        for (std::size_t i = 0; i < classEnv.size(); ++i)
                            if (classEnv.at(i) != vm_.undefined())     // skip a pre-declared slot never assigned
                                cls->slots.emplace(classEnv.nameAt(i), static_cast<uint32_t>(i));
                    }
                    Handle clsHandle = rs.add(vm_.alloc(std::move(cls)));
                    auto& klass = static_cast<ClassValue&>(vm_.arena().deref(clsHandle));
                    klass.selfHandle = clsHandle;
                    // Own the methods so their bodies may touch privates / resolve `_super_` against
                    // THIS class. Ownership must attach to the (class, method) BINDING, never be stamped
                    // on the shared function OBJECT: a function reachable elsewhere — a module-level fn
                    // adopted as a method, or one function assigned as a method of two classes — would
                    // otherwise have its single `ownerClass` field overwritten by the LAST class to
                    // reference it (corrupting `_super_`, and both falsely-denying AND letting an
                    // external call bypass privacy). So install an OWNED CLONE in the class scope and leave the
                    // original untouched; a method that calls a sibling as a free variable reaches it there too.
                    {
                        auto& classEnv = static_cast<EnvValue&>(vm_.arena().deref(classScope));
                        std::vector<std::pair<uint32_t, Handle>> owned;
                        for (const auto& [mname, slot] : klass.slots) {
                            Object& mo = vm_.arena().deref(classEnv.at(slot));
                            if (mo.kind() != ValueKind::Function) continue;
                            auto& fn = static_cast<KiFunction&>(mo);
                            auto clone = std::make_unique<KiFunction>(&fn.def(), fn.closure());
                            clone->sourceFile = fn.sourceFile;
                            clone->moduleName = fn.moduleName;
                            clone->savedName = fn.savedName;
                            clone->ownerClass = clsHandle;
                            clone->hasOwner = true;
                            owned.emplace_back(slot, rs.add(vm_.alloc(std::move(clone))));
                        }
                        for (auto& [slot, ch] : owned) classEnv.setAt(vm_.arena(), slot, ch);
                    }
                    vm_.registerClass(klass.name, clsHandle);  // qualified name key -> reconstruct to the right module's class
                    // Leave the class on the operand stack; the compiler binds cs.name right after via
                    // StoreLocal/StoreName (exactly like `var Name = ...`), so a non-captured class name
                    // lands in its frame slot rather than only the scope env — consistent with the slot
                    // model now that there is no unwritten-slot name-walk fallback to paper over it.
                    push(clsHandle);
                } break;

                case Op::GetAttr: {
                    Handle obj = peek(0);
                    Handle r = located(in.span, [&] {
                        return evalMemberGet(vm_, obj, proto.names[in.a], ownerClass(), hasOwner_, in.span);
                    });
                    pop();
                    push(r);
                } break;
                case Op::SetAttr: {
                    Handle obj = peek(0), value = peek(1);   // stack: [value, obj]
                    const std::string& name = proto.names[in.a];
                    located(in.span, [&] {
                        checkPrivateAccess(vm_, obj, name, ownerClass(), hasOwner_, in.span);
                        vm_.arena().deref(obj).setAttr(vm_, name, value);
                        return vm_.none();
                    });
                    pop(); pop();
                } break;
                case Op::GetItem: {
                    std::size_t n = in.a, base = stack_.size() - n;
                    Handle obj = stack_[base - 1];
                    std::vector<Handle> keys(stack_.begin() + static_cast<std::ptrdiff_t>(base), stack_.end());
                    Handle r = located(in.span, [&] { return vm_.arena().deref(obj).getItem(vm_, keys); });
                    stack_.resize(base - 1);
                    push(r);
                } break;
                case Op::SetItem: {
                    std::size_t n = in.a, base = stack_.size() - n;   // stack: [value, obj, keys...]
                    Handle obj = stack_[base - 1], value = stack_[base - 2];
                    std::vector<Handle> keys(stack_.begin() + static_cast<std::ptrdiff_t>(base), stack_.end());
                    located(in.span, [&] { vm_.arena().deref(obj).setItem(vm_, keys, value); return vm_.none(); });
                    stack_.resize(base - 2);
                } break;
                case Op::GetSlice: {
                    Handle obj = peek(3), start = peek(2), stop = peek(1), step = peek(0);
                    Handle r = located(in.span, [&] { return vm_.arena().deref(obj).slice(vm_, start, stop, step); });
                    pop(); pop(); pop(); pop();
                    push(r);
                } break;
                case Op::MakeSlice: {   // stack: start, stop, step -> a Slice value (a subscript key)
                    Handle start = peek(2), stop = peek(1), step = peek(0);
                    Handle s = vm_.alloc(std::make_unique<SliceVal>(start, stop, step));
                    pop(); pop(); pop();
                    push(s);
                } break;

                case Op::BuildList:
                case Op::BuildPack: {  // bare-comma packing builds the same List as a list literal —
                                       // one implementation, two opcodes kept only for disassembly clarity
                    std::size_t n = in.a, base = stack_.size() - n;
                    auto list = std::make_unique<ListVal>();
                    list->elems.reserve(n);
                    for (std::size_t i = 0; i < n; ++i) list->elems.push_back(stack_[base + i]);
                    Handle r = vm_.alloc(std::move(list));
                    stack_.resize(base);
                    push(r);
                } break;
                case Op::BuildSet: {
                    std::size_t n = in.a, base = stack_.size() - n;
                    auto set = std::make_unique<SetVal>();
                    located(in.span, [&] {
                        for (std::size_t i = 0; i < n; ++i) set->add(vm_.arena(), stack_[base + i]);
                        return vm_.none();
                    });
                    Handle r = vm_.alloc(std::move(set));
                    stack_.resize(base);
                    push(r);
                } break;
                case Op::BuildDict: {
                    std::size_t pairs = in.a, base = stack_.size() - 2 * pairs;
                    auto dict = std::make_unique<DictVal>();
                    located(in.span, [&] {
                        for (std::size_t i = 0; i < pairs; ++i)
                            dict->set(vm_.arena(), stack_[base + 2 * i], stack_[base + 2 * i + 1]);
                        return vm_.none();
                    });
                    Handle r = vm_.alloc(std::move(dict));
                    stack_.resize(base);
                    push(r);
                } break;

                case Op::FormatValue: {
                    Handle v = peek(0);
                    const FormatSpec& fs = proto.formatSpecs[in.a];   // pre-parsed at compile time
                    std::string s = located(in.span, [&] {
                        if (fs.isEmpty) return vm_.stringify(v);                  // f"{x}" -> stringify
                        if (fs.deferred) return applyFormatSpec(vm_, v, fs.raw);  // malformed: runtime error, as documented
                        return formatWithSpec(vm_, v, fs);
                    });
                    Handle r = detail::makeKnownString(vm_, std::move(s));
                    pop();
                    push(r);
                } break;
                case Op::BuildString: {
                    std::size_t n = in.a, base = stack_.size() - n;
                    std::string out;
                    for (std::size_t i = 0; i < n; ++i)
                        out += static_cast<const StrVal&>(vm_.arena().deref(stack_[base + i])).value();
                    Handle r = detail::makeKnownString(vm_, std::move(out));
                    stack_.resize(base);
                    push(r);
                } break;

                case Op::GetIter: {
                    Handle iterable = peek(0);
                    // Prefer a lazy (stream) cursor: pull one element per step so a large file / stdin is
                    // not buffered to EOF (A10-5). Fall back to eager iterate() for everything else.
                    auto lazy = located(in.span, [&] { return vm_.arena().deref(iterable).lazyIterate(vm_, iterable); });
                    auto cursor = std::make_unique<IterCursor>();
                    // Root freshly-materialised items across the alloc(cursor) below — alloc() runs a GC
                    // *before* it inserts the cursor, so the not-yet-rooted cursor's items would be swept
                    // (A05-1). The scope must outlive alloc, so it is hoisted here (not scoped to `else`);
                    // items produced by iterate() (fresh 1-char Strings, per-byte Integers, user _iter_
                    // results) are not the iterable's children(), so `iterable` on the stack can't protect them.
                    RootScope rs(vm_);
                    if (lazy) {
                        // The iterator may hold handles that are NOT the iterable (a user _iter_ returns a
                        // separate iterator object; map/filter/zip hold a function + source iterators) —
                        // root them across alloc(cursor)'s GC, exactly as the eager branch roots its items.
                        std::vector<Handle> held; lazy->roots(held);
                        for (Handle h : held) rs.add(h);
                        cursor->lazy = std::move(lazy);
                        cursor->source = iterable;   // keep the stream rooted for the loop's duration
                    } else {
                        auto items = located(in.span, [&] { return vm_.arena().deref(iterable).iterate(vm_); });
                        if (!items) {
                            const std::string type = vm_.arena().deref(iterable).typeName();
                            throw KiritoError(in.a ? notIterableError(proto.names[in.a - 1], type).message()
                                                   : "type '" + type + "' is not iterable",
                                              in.span);
                        }
                        for (Handle it : items.value()) rs.add(it);
                        cursor->items = std::move(items.value());
                    }
                    Handle r = vm_.alloc(std::move(cursor));  // rs still alive here → items survive the GC
                    pop();
                    push(r);
                } break;
                case Op::ForIter: { advanceCursor(in, ip); } break;
                case Op::ForIterUnpack: {
                    const UnpackSpec& spec = proto.unpacks[proto.code[ip].a];
                    if (static_cast<IterCursor&>(vm_.arena().deref(peek(0))).lazy) {
                        // The parts go straight onto the operand stack, a GC root. Nothing the pull runs can
                        // resize it: every nested call executes on a stack of its own.
                        const std::size_t base = stack_.size();
                        LazyIterator& source = *static_cast<IterCursor&>(vm_.arena().deref(peek(0))).lazy;
                        stack_.resize(base + spec.count);
                        const PullResult pulled = located(in.span, [&] {
                            return source.nextUnpacked(vm_, std::span(stack_.data() + base, spec.count));
                        });
                        if (pulled == PullResult::Filled) {
                            std::reverse(stack_.begin() + static_cast<std::ptrdiff_t>(base), stack_.end());  // slot 0 on top
                            ++ip;
                            break;
                        }
                        stack_.resize(base);
                        if (pulled == PullResult::Exhausted) { pop(); ip = in.a; break; }
                    }
                    advanceCursor(in, ip);
                } break;
                case Op::Materialize: {
                    RootScope rs(vm_);
                    auto list = std::make_unique<ListVal>();
                    list->elems = located(in.span, [&] { return rootedIterate(vm_, peek(0), rs, proto.names[in.a].c_str()); });
                    Handle r = vm_.alloc(std::move(list));
                    pop();
                    push(r);
                } break;
                case Op::AppendKey: {
                    static_cast<ListVal&>(vm_.arena().deref(peek(3))).append(vm_.arena(), peek(0));
                    pop();
                } break;
                case Op::SortByKeys: {
                    auto sorted = std::make_unique<ListVal>();
                    sorted->elems = located(in.span, [&] {   // both Lists are ours alone: no user code can resize them
                        return sortByKeys(vm_, static_cast<const ListVal&>(vm_.arena().deref(peek(0))).elems,
                                          static_cast<const ListVal&>(vm_.arena().deref(peek(1))).elems, in.a != 0);
                    });
                    Handle r = vm_.alloc(std::move(sorted));
                    pop(); pop();
                    push(r);
                } break;
                case Op::ExtremumStep: {
                    const std::size_t best = stack_.size() - 5, bestKey = best + 1;
                    const Handle key = peek(0), item = peek(1);
                    if (stack_[best].generation == 0 ||   // no element yet
                        located(in.span, [&] { return extremumReplaces(vm_, stack_[bestKey], key, in.a != 0); })) {
                        stack_[best] = item;
                        stack_[bestKey] = key;
                    }
                    pop(); pop();
                } break;
                case Op::ExtremumEnd: {
                    pop();
                    if (peek(0).generation == 0) throw KiritoError(emptyExtremumError(in.a != 0), in.span);
                } break;
                case Op::Unpack: {
                    const UnpackSpec& spec = proto.unpacks[in.a];
                    Handle iterable = peek(0);   // stays rooted while spreadValues iterates/allocates
                    std::vector<Handle> slots = located(in.span, [&] {
                        return spreadValues(vm_, iterable, spec.count, spec.starIndex, in.span);
                    });
                    pop();  // drop the iterable
                    for (std::size_t i = spec.count; i-- > 0;) push(slots[i]);  // reversed: slot 0 ends on top
                } break;
                case Op::SwitchDispatch: {
                    // O(1): hash the subject's key ONCE and jump to the precompiled arm offset (or the
                    // default). A non-scalar / NaN subject has no key -> default.
                    Handle subj = pop();
                    const SwitchTable& tbl = proto.switches[in.a];
                    auto sk = scalarSwitchKey(vm_, subj);
                    ip = tbl.defaultTarget;
                    if (sk) {
                        auto it = tbl.targets.find(*sk);
                        if (it != tbl.targets.end()) ip = it->second;
                    }
                } break;

                case Op::SetupBlock: { blocks_.push_back({in.a, stack_.size()}); } break;
                case Op::PopBlock: { blocks_.pop_back(); } break;
                case Op::Reraise: {
                    // The very exception that was caught, so its traceback (the frames below this one), its
                    // location, its kind (an interpreter error stays one) and its depth (PEP-479) are kept.
                    pop();
                    if (!inFlight_.error) throw KiritoError("internal error: re-raise with no exception in flight", in.span);
                    std::rethrow_exception(inFlight_.error);
                } break;
                case Op::EnterCleanup: {
                    const CleanupCall& call = proto.cleanupCalls[in.a];
                    cleanupResume_[call.routine] = static_cast<uint32_t>(ip);
                    ip = call.entry;
                } break;
                case Op::LeaveCleanup: { ip = cleanupResume_[in.a]; } break;
                case Op::SaveExcSpan: { excSpans_[in.a] = inFlight_; } break;
                case Op::RestoreExcSpan: { inFlight_ = excSpans_[in.a]; } break;
                case Op::ExcMatch: {
                    Handle type = pop(), exc = pop();
                    // A typed `catch` whose type expression is not a type (None, an Integer, an
                    // instance) must fail loudly here — the same validity check isinstance uses —
                    // rather than silently never matching and hiding a dead handler.
                    if (!isValidTypeSpec(vm_, type))
                        throw KiritoError("catch type must be a class, a built-in type, or a type-name String", in.span);
                    located(in.span, [&] { requireKnownTypeName(vm_, type, "catch"); });   // at the catch clause
                    push(vm_.makeBool(isInstanceOf(vm_, exc, type)));
                } break;
                case Op::Throw: { Handle v = pop(); KiritoThrow t{v, in.span}; t.depth = static_cast<int>(vm_.callDepth() + in.a); throw t; } break;
                case Op::Return: { return pop(); } break;
                default: {
                    // An opcode the dispatch doesn't know means a corrupt/truncated Proto — a VM
                    // invariant violation, not a program error. Fail loudly instead of misbehaving.
                    throw KiritoError("internal error: unknown bytecode opcode", in.span);
                } break;
            }
            }
            return vm_.none();  // a Proto always ends in Return; reaching here means ip ran off the end
          } catch (KiritoError& e) {
            // Internal/runtime errors are surfaced to Kirito `catch` as a String exception value.
            // Catch KiritoError BEFORE KiritoThrow — KiritoError derives from KiritoThrow, so
            // swapping the order would send a KiritoError into the throw-handler with
            // .value == Handle{} and mis-unwind.
            traceThisFrame(e, ip, proto, SourceSpan{});
            Handle s = detail::makeKnownString(vm_, diagnosticText(e.message()));
            if (!unwind(s, e.span, ip)) throw;
            vm_.setLastTraceback(e.traceback);
          } catch (KiritoThrow& t) {  // non-const: append this frame to the traceback before re-throwing
            traceThisFrame(t, ip, proto, t.span);   // innermost frame -> the exception's true origin line
            if (!unwind(t.value, t.span, ip)) throw;
            vm_.setLastTraceback(t.traceback);  // handled here -> expose the chain to sys.traceback()
          } catch (const std::exception& e) {
            // Any other native exception is also catchable (as a String), guarding the whole boundary.
            // Mirror the two arms above: record THIS frame in a fresh traceback and, when handled here,
            // expose it via sys.traceback() — otherwise the handler would see the PREVIOUS error's stale
            // chain and this failing frame would be missing (A04-2).
            std::vector<TraceFrame> tb;
            appendFrame(tb, ip, proto);
            Handle s = detail::makeKnownString(vm_, diagnosticText(e.what()));
            if (!unwind(s, SourceSpan{}, ip)) throw;
            vm_.setLastTraceback(tb);
          }
        }
    }

private:
    static constexpr std::size_t kScope = 0, kResult = 1, kOwner = 2, kOperandBase = 3;
    Handle scope() const { return stack_[kScope]; }
    Handle ownerClass() const { return stack_[kOwner]; }
    Handle result() const { return stack_[kResult]; }
    void setResult(Handle h) { stack_[kResult] = h; }
    void push(Handle h) { stack_.push_back(h); }
    Handle pop() { Handle h = stack_.back(); stack_.pop_back(); return h; }
    Handle peek(std::size_t fromTop) const { return stack_[stack_.size() - 1 - fromTop]; }
    // Slot-addressed locals live just above the reserved scope/result/owner slots (the operand stack
    // sits above them); reserved once at frame entry and never popped, so these indices stay valid.
    // ForIter: push the next element of the cursor on top, or drop the cursor and jump when exhausted.
    void advanceCursor(const Instr& in, std::size_t& ip) {
        auto& cursor = static_cast<IterCursor&>(vm_.arena().deref(peek(0)));
        std::optional<Handle> element;
        if (!cursor.lazy) {
            if (cursor.idx < cursor.items.size()) element = cursor.items[cursor.idx++];
        } else {
            // The cursor is on the operand stack, a GC root, so it survives an allocating next(); the
            // element is pushed at once, so there is no unrooted gap.
            element = located(in.span, [&] { return cursor.lazy->next(vm_); });
        }
        if (element) push(*element);
        else { pop(); ip = in.a; }
    }
    Handle getLocal(uint32_t i) const { return stack_[kOperandBase + i]; }
    void setLocal(uint32_t i, Handle h) { stack_[kOperandBase + i] = h; }
    // The EnvValue `depth` hops up the scope chain from this frame — the target of LoadVar/AssignVar.
    EnvValue& envAtDepth(uint16_t depth) {
        Handle s = scope();
        for (uint16_t d = 0; d < depth; ++d) s = static_cast<EnvValue&>(vm_.arena().deref(s)).parent();
        return static_cast<EnvValue&>(vm_.arena().deref(s));
    }

    template <typename F>
    auto located(SourceSpan span, F&& fn) -> decltype(fn()) {
        try {
            return fn();
        } catch (KiritoError& err) {
            if (err.span.line == 0) err.span = span;
            throw;
        }
    }

    // Route an in-flight exception to the innermost active try/with block: pop it, unwind the operand
    // stack to that block's height, hand it the exception value, and jump to its handler. Returns
    // false (leaving state untouched) when no block is active — the exception escapes this frame.
    // The exception itself is remembered (with its span), so a later Reraise re-throws exactly it.
    bool unwind(Handle exc, SourceSpan span, std::size_t& ip) {
        if (blocks_.empty()) return false;
        inFlight_ = InFlight{span, std::current_exception()};   // called inside the catch of that exception
        Block b = blocks_.back();
        blocks_.pop_back();
        stack_.resize(b.stackHeight);
        push(exc);
        ip = b.target;
        return true;
    }

    // Record THIS frame on an unwinding error's traceback: its label + file + the line it was executing
    // (the faulting instruction for the innermost frame, the call site for the outer ones). Called once
    // per frame the exception passes through, building the chain innermost-first.
    // An instruction inside inlined bodies adds the frames the real calls would have had: the innermost
    // body's function at the executing line, each enclosing one (and finally this frame) at its call line.
    // Once per exception: a `finally` or `with` re-raises the exception it caught, which then passes this frame again.
    void traceThisFrame(KiritoThrow& t, std::size_t ip, const Proto& proto, SourceSpan originSpan) {
        if (t.tracedFrame == this) return;
        appendFrame(t.traceback, ip, proto, originSpan);
        t.tracedFrame = this;
    }
    void appendFrame(std::vector<TraceFrame>& tb, std::size_t ip, const Proto& proto, SourceSpan originSpan = {}) {
        const std::vector<Instr>& code = proto.code;
        uint32_t ln = (ip >= 1 && ip <= code.size()) ? code[ip - 1].span.line : 0;
        // For the INNERMOST frame of a thrown value (tb still empty), prefer the exception's own origin
        // line, so the innermost traceback frame always agrees with the `error:` line. Outer frames (tb
        // non-empty) keep the call site. Only the KiritoThrow arm passes an origin (a KiritoError's span may
        // be another chunk).
        if (tb.empty() && originSpan.line != 0) ln = originSpan.line;
        const std::size_t pc = ip - 1;
        for (auto site = proto.inlineSites.rbegin(); site != proto.inlineSites.rend() && ip >= 1; ++site) {
            if (pc < site->begin || pc >= site->end) continue;
            tb.push_back(TraceFrame{site->function, vm_.currentChunkFile(), ln});
            ln = site->callLine;
        }
        tb.push_back(TraceFrame{frameLabel_, vm_.currentChunkFile(), ln});
    }

    struct Block {
        uint32_t target;        // ip of the handler/finally landing pad
        std::size_t stackHeight;  // operand-stack size at SetupBlock (restored on unwind)
    };

    KiritoVM& vm_;
    std::vector<Handle> stack_;
    std::vector<Block> blocks_;
    // The exception currently being unwound in this frame, for a Reraise: the exception itself and its span.
    struct InFlight {
        SourceSpan span{};
        std::exception_ptr error;
    };
    InFlight inFlight_;
    // One slot per try that may re-raise in this Proto, holding that try's in-flight exception across its
    // finally body (or its handlers' type tests) — the C++ half of the same parking the exception VALUE gets in
    // a hidden local, and for the same reason: a nested try/catch inside the finally has its own unwind(), which
    // overwrites inFlight_, and the outer Reraise would then re-raise the inner (already handled) exception.
    // Addressed by slot rather than pushed/popped, so a break/return/throw leaving the finally early cannot
    // desynchronize it.
    std::vector<InFlight> excSpans_;
    // Per cleanup routine (a finally body or a with-exit, compiled once): the instruction it returns to.
    std::vector<uint32_t> cleanupResume_;
    bool hasOwner_;
    std::string frameLabel_;  // function name / "<function>" / "<module>" — for traceback frames
};

inline Handle runBytecodeBody(KiritoVM& vm, Handle scope, const ast::Block& body, Handle ownerClass,
                              bool hasOwner, bool isFunction, std::string frameLabel,
                              const ast::FunctionExpr* fnDef, std::span<const Handle> paramValues) {
    // Root the scope (and owning class) across BOTH compilation and execution: first-run compilation
    // materialises constants and so may trigger GC, and the top-level scope is not otherwise rooted
    // here (unlike a function call scope, which callFull already roots). The BytecodeVM re-roots them
    // too once constructed; this just covers the compile window before it exists.
    RootScope rs(vm);
    rs.add(scope);
    if (hasOwner) rs.add(ownerClass);
    const Proto* proto = protoForBody(vm, body, isFunction, fnDef);
    BytecodeVM bc(vm, scope, ownerClass, hasOwner, std::move(frameLabel));
    return bc.run(*proto, paramValues);
}

inline Handle runBytecodeExpr(KiritoVM& vm, Handle scope, const ast::Expr& e, Handle ownerClass, bool hasOwner,
                              std::string frameLabel) {
    RootScope rs(vm);
    rs.add(scope);
    if (hasOwner) rs.add(ownerClass);
    const Proto* proto = protoForExpr(vm, e);
    BytecodeVM bc(vm, scope, ownerClass, hasOwner, std::move(frameLabel));
    return bc.run(*proto);
}

}  // namespace kirito

#endif
