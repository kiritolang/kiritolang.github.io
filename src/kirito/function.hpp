#ifndef KIRITO_FUNCTION_HPP
#define KIRITO_FUNCTION_HPP

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "ast.hpp"
#include "handle.hpp"
#include "object.hpp"

namespace kirito {

// A C++ callable exposed to Kirito: receives its args as handles plus the VM (to allocate
// results / dereference operands) and returns a handle. This is how built-in functions, bound
// methods, and embedder-registered functions all appear to the evaluator — identical to a
// Kirito function.
using NativeFn = std::function<Handle(KiritoVM&, std::span<const Handle>)>;

// (NamedArg — a keyword call argument — now lives in handle.hpp so the class/instance call paths
// can see it too; it is still spelled `kirito::NamedArg` everywhere.)

// A variadic native that ALSO receives keyword arguments (positional *args + named). Used for the
// few builtins that are both variadic and want named options (e.g. io.print(..., stream=f)).
using NativeFnKw = std::function<Handle(KiritoVM&, std::span<const Handle>, std::span<const NamedArg>)>;

// One declared parameter of a native function's signature, so native functions can describe
// themselves (for `inspect`) and accept keyword arguments / defaults exactly like Kirito functions.
// Construct as {"x"}, {"x", "Integer"} (annotated), or {"x", "Integer", defaultHandle} (with default).
struct NativeParam {
    std::string name;
    std::string annotation;     // "" if unannotated
    bool hasDefault = false;
    Handle defaultValue{};      // valid iff hasDefault
    NativeParam(std::string n, std::string ann = "") : name(std::move(n)), annotation(std::move(ann)) {}
    NativeParam(std::string n, std::string ann, Handle def)
        : name(std::move(n)), annotation(std::move(ann)), hasDefault(true), defaultValue(def) {}
};

// The messages of a call whose keyword or missing arguments do not fit the callee's parameters, one wording
// for every callable (native functions, built-in methods and Kirito functions): the callee is named as
// `name()`, an anonymous Kirito function as `function`.
inline std::string calleeLabel(const std::string& name) { return name.empty() ? "function" : name + "()"; }
inline KiritoError unexpectedKeywordError(const std::string& callee, const std::string& keyword) {
    return KiritoError(calleeLabel(callee) + " got an unexpected keyword argument '" + keyword + "'");
}
inline KiritoError repeatedArgumentError(const std::string& callee, const std::string& param) {
    return KiritoError(calleeLabel(callee) + " got multiple values for argument '" + param + "'");
}
inline KiritoError missingArgumentError(const std::string& callee, const std::string& param) {
    return KiritoError(calleeLabel(callee) + " missing required argument '" + param + "'");
}

// The one message for any callable given more positional arguments than it takes. `note` qualifies the counts when
// they include something the caller did not type.
inline KiritoError tooManyPositionalError(const std::string& callee, std::size_t declared, std::size_t given,
                                          const std::string& note = "") {
    return KiritoError(calleeLabel(callee) + " takes at most " + std::to_string(declared) + " positional argument(s) but " +
                       std::to_string(given) + " given" + note);
}
// The message for fewer positional arguments than a callable needs, where no parameter name is at hand to say
// which one is missing (a native that reads its arguments by position, `requireArgs`).
inline KiritoError tooFewPositionalError(const std::string& callee, std::size_t required, std::size_t given) {
    return KiritoError(calleeLabel(callee) + " takes at least " + std::to_string(required) + " positional argument(s) but " +
                       std::to_string(given) + " given");
}
[[noreturn]] inline void throwTooManyPositional(const std::string& name, std::size_t declared, std::size_t given) {
    throw tooManyPositionalError(name, declared, given);
}

class NativeFunction : public Object {
public:
    // Each constructor rejects what would otherwise fail only at the first call, far from its cause: an empty
    // callable (std::bad_function_call) and, in a signature, a parameter name given twice (bindArgs would bind a
    // keyword to the first and report the second as missing).
    NativeFunction(std::string name, NativeFn fn, std::vector<Handle> captures = {})
        : name_(std::move(name)), fn_(std::move(fn)), captures_(std::move(captures)) {
        requireCallable(static_cast<bool>(fn_));
    }
    // With a declared signature: enables keyword arguments, defaults, and a precise `inspect`.
    NativeFunction(std::string name, std::vector<NativeParam> sig, std::string returnType, NativeFn fn,
                   std::vector<Handle> captures = {})
        : name_(std::move(name)), fn_(std::move(fn)), captures_(std::move(captures)),
          sig_(std::move(sig)), returnType_(std::move(returnType)), hasSig_(true) {
        requireCallable(static_cast<bool>(fn_));
        requireDistinctParams();
    }
    // Variadic AND keyword-aware: keeps the raw positional protocol but also receives named args.
    NativeFunction(std::string name, NativeFnKw kwfn, std::vector<Handle> captures = {})
        : name_(std::move(name)), kwFn_(std::move(kwfn)), captures_(std::move(captures)),
          acceptsKwargs_(true) {
        requireCallable(static_cast<bool>(kwFn_));
    }

    ValueKind kind() const override { return ValueKind::NativeFunction; }
    std::string typeName() const override { return "Function"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<function " + name_ + ">"; }
    bool equals(const ObjectArena&, const Object& other) const override { return this == &other; }
    Handle call(KiritoVM& vm, std::span<const Handle> args) override {
        if (acceptsKwargs_) return kwFn_(vm, args, {});
        // A signatured native invoked with the wrong positional count must have its arguments BOUND
        // (defaults filled, or a clean "missing required argument" thrown) — otherwise an impl that
        // reads a defaulted slot reads past `args`, which is UB (a heap-buffer-overflow). The bytecode
        // VM binds via applyCall, but a DIRECT Object::call — the public `Value::call`, and stdlib
        // callback sites like `deref(fn).call(vm, args)` — lands here, so bind here too: this virtual
        // entry point is the one place that guarantees no impl ever sees an under-length span.
        // bindArgs allocates nothing — every handle it returns is an existing positional (kept alive by
        // the caller) or a default (a child of this native, hence a GC root for the call's duration) —
        // so the bound vector needs no extra rooting.
        if (hasSig_ && args.size() != sig_.size()) return fn_(vm, bindArgs(args, {}));
        return fn_(vm, args);
    }
    // Call with named arguments, by the rule a Kirito call uses: a keyword-aware native receives them, a
    // signatured one binds them to its parameters, and any other native accepts none.
    Handle callKw(KiritoVM& vm, std::span<const Handle> args, std::span<const NamedArg> named) override {
        if (acceptsKwargs_) return kwFn_(vm, args, named);
        if (named.empty()) return call(vm, args);
        if (!hasSig_) throw unexpectedKeywordError(name_, named.front().name);
        return fn_(vm, bindArgs(args, named));   // bindArgs allocates nothing: see call()
    }

    const std::string& name() const { return name_; }
    bool acceptsKwargs() const { return acceptsKwargs_; }
    bool hasSignature() const { return hasSig_; }
    const std::vector<NativeParam>& params() const { return sig_; }
    const std::string& returnType() const { return returnType_; }

    // Resolve positional + named call arguments against the declared signature into the flat
    // positional vector the implementation expects: positional fill, then keywords by name, then
    // defaults, with clear errors for too-many/unknown/duplicate/missing. Only callable when
    // hasSignature() — signatureless natives keep their raw positional protocol.
    std::vector<Handle> bindArgs(std::span<const Handle> positional,
                                 std::span<const NamedArg> named) const {
        std::vector<Handle> out(sig_.size());
        std::vector<bool> set(sig_.size(), false);
        if (positional.size() > sig_.size()) throwTooManyPositional(name_, sig_.size(), positional.size());
        for (std::size_t i = 0; i < positional.size(); ++i) { out[i] = positional[i]; set[i] = true; }
        for (const auto& na : named) {
            std::size_t idx = sig_.size();
            for (std::size_t i = 0; i < sig_.size(); ++i) if (sig_[i].name == na.name) { idx = i; break; }
            if (idx == sig_.size())
                throw unexpectedKeywordError(name_, na.name);
            if (set[idx])
                throw repeatedArgumentError(name_, na.name);
            out[idx] = na.value; set[idx] = true;
        }
        for (std::size_t i = 0; i < sig_.size(); ++i)
            if (!set[i]) {
                if (!sig_[i].hasDefault)
                    throw missingArgumentError(name_, sig_[i].name);
                out[i] = sig_[i].defaultValue;
            }
        return out;
    }

    // Bound methods capture their receiver here so the GC keeps it alive while the method exists;
    // default values are roots too.
    void children(std::vector<Handle>& out) const override {
        out.insert(out.end(), captures_.begin(), captures_.end());
        for (const auto& p : sig_) if (p.hasDefault) out.push_back(p.defaultValue);
    }

private:
    void requireCallable(bool callable) const {
        if (!callable) throw KiritoError("NativeFunction '" + name_ + "': the C++ callable is empty");
    }
    void requireDistinctParams() const {
        for (std::size_t i = 0; i < sig_.size(); ++i)
            for (std::size_t j = 0; j < i; ++j)
                if (sig_[i].name == sig_[j].name)
                    throw KiritoError("NativeFunction '" + name_ + "': parameter '" + sig_[i].name + "' is declared twice");
    }

    std::string name_;
    NativeFn fn_;
    NativeFnKw kwFn_;
    std::vector<Handle> captures_;
    std::vector<NativeParam> sig_;
    std::string returnType_;
    bool hasSig_ = false;
    bool acceptsKwargs_ = false;
};

// A Kirito-defined function value. It points at its AST definition (owned by the VM, which keeps
// every parsed chunk alive) and captures a handle to its defining scope — that capture is what
// makes closures work and is a GC root via children().
class KiFunction : public Object {
public:
    KiFunction(const ast::FunctionExpr* def, Handle closure) : def_(def), closure_(closure) {}

    const ast::FunctionExpr& def() const { return *def_; }
    Handle closure() const { return closure_; }

    // The name tracebacks and arity errors call this function by: its definition's binding name, or the
    // name it was saved under when it was rebuilt by serialize/dump (whose re-parse binds it to a
    // loader-internal variable). Name resolution never reads it.
    const std::string& name() const { return savedName ? *savedName : def_->name; }
    std::optional<std::string> savedName;   // set only on a rebuilt function ("" for an anonymous one)

    // When this function is a class method, the class it belongs to (so its body may access
    // private members of instances of that class). hasOwner is false for plain functions.
    Handle ownerClass{};
    bool hasOwner = false;

    // The chunk (file / frozen-module name) this function was defined in, so an error escaping a
    // call is attributed to the right file — not to whichever script happened to invoke it.
    std::string sourceFile;
    // The module this function was defined in (its clean import name, or "" for main/stdlib). Carried
    // so a class defined inside this function is qualified against its DEFINING module, even when the
    // function is called from another module. See KiritoVM::currentModuleName.
    std::string moduleName;
    // Interned chunk-name indices, cached on the first call so callFull pushes the current chunk without
    // copying sourceFile/moduleName per call (A2). UINT32_MAX = not yet interned.
    mutable uint32_t sourceFileIdx = UINT32_MAX;
    mutable uint32_t moduleNameIdx = UINT32_MAX;

    ValueKind kind() const override { return ValueKind::Function; }
    std::string typeName() const override { return "Function"; }
    bool truthy() const override { return true; }
    std::string str(StringifyCtx&) const override { return "<function>"; }
    bool equals(const ObjectArena&, const Object& other) const override { return this == &other; }
    void children(std::vector<Handle>& out) const override {
        out.push_back(closure_);
        if (hasOwner) out.push_back(ownerClass);
    }

    Handle call(KiritoVM&, std::span<const Handle> args) override;

    using NamedArg = kirito::NamedArg;  // call sites refer to KiFunction::NamedArg
    // Full call path supporting positional + named args, defaults, and annotation enforcement.
    // `hiddenLeading` is the count of implicit leading args the caller spliced in (1 for a bound
    // method's / constructor's `self`), subtracted from arity-error counts so the numbers match what
    // the user actually typed (A09-3). `callee` names the function in argument errors when the user called it by
    // another name (a class's `_init_` is called as the class); empty means its own name.
    Handle callFull(KiritoVM&, std::span<const Handle> positional, std::span<const NamedArg> named,
                    std::size_t hiddenLeading = 0, const std::string& callee = "");
    Handle callKw(KiritoVM& vm, std::span<const Handle> args, std::span<const NamedArg> named) override {
        return callFull(vm, args, named);
    }

private:
    const ast::FunctionExpr* def_;
    Handle closure_;
};

}  // namespace kirito

#endif
