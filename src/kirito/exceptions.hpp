#ifndef KIRITO_EXCEPTIONS_HPP
#define KIRITO_EXCEPTIONS_HPP

// The two exception types the interpreter uses share a single std::exception base so any C++
// embedder can catch either uniformly:
//
//     KiritoThrow                          (derives from std::exception)
//         │
//         └── KiritoError                  (adds a std::string message)
//
// KiritoThrow is the raw Kirito `throw <value>` — it carries a Handle for the value the user
// threw, so Kirito's typed catch (`catch String as e:`, `catch MyClass as e:`) can route on the
// value's actual type. KiritoError is what the C++ side of the interpreter emits for its own
// diagnostics (parse errors, type mismatches, div-by-zero, etc.) — it carries a std::string
// message and no live value handle; the Kirito `try/catch` machinery promotes it to a Kirito
// String at the catch site (see bytecode_vm.hpp).
//
// Because KiritoError IS-A KiritoThrow, catch order matters where the two are distinguished:
// put the more-derived `catch (KiritoError&)` first, then `catch (KiritoThrow&)`.

#include "common.hpp"    // SourceSpan, TraceFrame
#include "handle.hpp"    // Handle

#include <exception>
#include <string>
#include <vector>

namespace kirito {

class KiritoThrow : public std::exception {
public:
    // Kirito `throw <value>` ctor: carries the raw value handle across the C++ stack unwind.
    KiritoThrow(Handle v, SourceSpan s = {}) : value(v), span(s) {}

    Handle value{};                       // Handle{} on a KiritoError-derived (no live value)
    SourceSpan span{};                    // throw / assert site (file:line:col)
    std::string file;                     // defining chunk of the function that threw ("" = entry)
    std::vector<TraceFrame> traceback;    // call chain — filled as the throw unwinds VM frames
    int depth = -1;                       // VM call depth at the throw site (set by Op::Throw);
                                          // -1 for a C++ KiritoError. Used for strict PEP-479 attribution
                                          // of a generator's own StopIteration vs one leaking from deeper.
    const void* tracedFrame = nullptr;    // the VM frame that last added itself to `traceback`: a `finally`
                                          // or `with` there re-raises this very exception, already traced

    // No VM here, so we cannot stringify `value`. Return a stable generic label; a runSource-style
    // wrapper that catches an escaping KiritoThrow typically re-throws it as a KiritoError with
    // a "uncaught exception: <str(value)>" message so end-user-facing messages are readable.
    const char* what() const noexcept override { return "Kirito value thrown"; }

protected:
    // For derived classes that carry no live value handle.
    KiritoThrow() = default;
};

// KiritoError — a C++/interpreter-side diagnostic. Not tied to a live Kirito value, but Kirito's
// try/catch still catches it (the runtime promotes .what() into a Kirito String value at the
// catch site). Ordering: this derives from KiritoThrow, so `catch (KiritoError&)` MUST come
// before `catch (KiritoThrow&)` at any site that treats them differently.
class KiritoError : public KiritoThrow {
public:
    explicit KiritoError(std::string message, SourceSpan sp = {})
        : KiritoThrow(), message_(std::move(message)) { span = sp; }

    const char* what() const noexcept override { return message_.c_str(); }
    const std::string& message() const noexcept { return message_; }   // whole; what() ends at a NUL in it

private:
    std::string message_;
};

// Single source of the "unhashable type" diagnostic, raised identically by every hash entry point
// (Object::hash, the Dict/Set key guard, the `hash` builtin, the value.hpp wrapper). One spelling so
// the message can't drift across sites. `typeName` is the offending value's type (or class) name.
inline KiritoError unhashableError(const std::string& typeName) {
    return KiritoError("unhashable type '" + typeName + "'");
}

// Single source of the unsupported-operator diagnostics, for every type and for sorting (which orders with '<'):
// the message names the operator and both operand types, so `x - y` in a long expression says which part failed.
inline KiritoError unsupportedBinaryError(const std::string& left, BinOp op, const std::string& right) {
    return KiritoError("type '" + left + "' does not support the binary operator '" + binOpSymbol(op) + "' with '" +
                       right + "'");
}
// A value that cannot be iterated, as the code asking for its elements words it ("sum() argument is not iterable"),
// plus the value's type: Object::iterate gives nothing for such a value, and the caller reports it with this.
inline KiritoError notIterableError(const std::string& context, const std::string& typeName) {
    return KiritoError(context + ", got '" + typeName + "'");
}
// Single source of the error of an argument of the wrong type: `who` names the function or method and the parameter
// ("find start"), `want` the type it takes and `got` the type it was given.
inline KiritoError argTypeError(const std::string& who, const std::string& want, const std::string& got) {
    return KiritoError(who + " expected " + want + ", got '" + got + "'");
}
// Single source of the error of an index past either end of a sequence: `what` names the sequence or the operation
// ("List", "range", "List.pop"), `index` is the index as given (a negative one before it counted from the end).
inline KiritoError indexOutOfRange(const std::string& what, int64_t index, uint64_t length) {
    return KiritoError(what + " index " + std::to_string(index) + " out of range for length " + std::to_string(length));
}
inline KiritoError unsupportedUnaryError(const std::string& typeName, UnOp op) {
    return KiritoError("type '" + typeName + "' does not support the unary operator '" + unOpSymbol(op) + "'");
}

}  // namespace kirito

#endif
