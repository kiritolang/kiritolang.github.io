#ifndef KIRITO_COMMON_HPP
#define KIRITO_COMMON_HPP

#include <algorithm>
#include <cfloat>
#include <concepts>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <optional>
#include <string_view>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#  include <sys/types.h>
#endif

// AddressSanitizer/ThreadSanitizer detection (GCC defines __SANITIZE_ADDRESS__; Clang exposes
// __has_feature). Sanitizer builds use much larger native frames (redzones + shadow), so recursive
// descents (the parser, the compiler) overflow the stack at a far shallower depth — the depth guards
// below pick a lower bound under a sanitizer so they throw a clean error instead of crashing. Defined
// here, in the first-included header, so every translation unit (parser, vm, ...) sees it.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)  // GCC: asan / tsan
#  define KIRITO_SANITIZER_BUILD 1
#elif defined(__has_feature)                                       // Clang
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#    define KIRITO_SANITIZER_BUILD 1
#  endif
#endif

// Two silent failures of a misconfigured 32-bit build, made loud. x87 arithmetic keeps extra precision in
// registers, so a Float result would depend on register spills and differ from every other platform; and
// 32-bit file offsets corrupt positions beyond 2 GB. CMakeLists.txt sets the flags; an embedder compiling
// for 32-bit x86 needs the same ones.
static_assert(FLT_EVAL_METHOD == 0 || FLT_EVAL_METHOD == 1,
              "Kirito needs IEEE double arithmetic: compile 32-bit x86 with -msse2 -mfpmath=sse");
#if defined(__unix__) || defined(__APPLE__)
static_assert(sizeof(off_t) == 8, "Kirito needs 64-bit file offsets: compile with -D_FILE_OFFSET_BITS=64");
#endif

namespace kirito {

// A usage rule of the C++ API whose violation would corrupt memory and that cannot be reported by throwing (it is
// checked in a destructor, or on a path that must not unwind): always checked, in every build — unlike `assert`, which
// NDEBUG (the Release build type) removes — and fatal, with the rule on stderr. A KiritoError is the report for any
// misuse that can throw instead.
inline void invariant(bool holds, const char* rule) noexcept {
    if (holds) return;
    std::fprintf(stderr, "kirito: invariant violated: %s\n", rule);
    std::fflush(stderr);
    std::abort();
}

// A non-negative count or index as a size_t, SATURATING where size_t is narrower (32-bit targets). A
// request too big for the machine thus stays too big, and the bounds or "too large" check that follows
// rejects it with the same message as on 64-bit; a plain cast would turn 2^32 + 1 into a valid-looking 1.
template <std::integral Int>
constexpr std::size_t toSize(Int v) noexcept {
    using U = std::make_unsigned_t<Int>;
    if constexpr (sizeof(Int) > sizeof(std::size_t))
        if (static_cast<U>(v) > std::numeric_limits<std::size_t>::max()) return std::numeric_limits<std::size_t>::max();
    return static_cast<std::size_t>(v);
}

// Position of a token / node in source, for diagnostics. 1-based line/col.
struct SourceSpan {
    uint32_t line = 0;
    uint32_t col = 0;
    uint32_t length = 0;
};

// Shared operator vocabulary used by the AST, the value protocol, and the evaluator alike, so
// none of them needs to know the others' enums.
enum class BinOp { Add, Sub, Mul, Div, FloorDiv, Mod, Pow, Eq, Ne, Lt, Le, Gt, Ge, In, NotIn };
// The operator as it is written in Kirito source, for error messages.
constexpr const char* binOpSymbol(BinOp op) {
    switch (op) {
        case BinOp::Add: return "+";
        case BinOp::Sub: return "-";
        case BinOp::Mul: return "*";
        case BinOp::Div: return "/";
        case BinOp::FloorDiv: return "//";
        case BinOp::Mod: return "%";
        case BinOp::Pow: return "**";
        case BinOp::Eq: return "==";
        case BinOp::Ne: return "!=";
        case BinOp::Lt: return "<";
        case BinOp::Le: return "<=";
        case BinOp::Gt: return ">";
        case BinOp::Ge: return ">=";
        case BinOp::In: return "in";
        case BinOp::NotIn: return "not in";
    }
    return "?";
}
enum class UnOp { Neg, Not };
constexpr const char* unOpSymbol(UnOp op) { return op == UnOp::Neg ? "-" : "not"; }

// One frame of an error's call-stack traceback — the function, source file, and line that were
// executing. Accumulated as an error unwinds (each escaped VM frame appends itself, innermost first),
// so a "Traceback (most recent call last)" can be reconstructed. VM-local: lives only on
// the in-flight exception and the VM's last-traceback snapshot.
struct TraceFrame {
    std::string function;  // the function's name, "<function>" (anonymous), or "<module>" (top level)
    std::string file;      // source chunk the frame was running in
    uint32_t line = 0;     // line being executed (the call site for outer frames, the error site innermost)
};

// Render a traceback as a "most recent call last" block: the accumulated frames are
// innermost-first, so print them in reverse (outermost frame first, the error site last). Empty for
// an empty traceback. Shared by `sys.traceback()` and the CLI's uncaught-error reporter.
inline std::string formatTraceback(const std::vector<TraceFrame>& tb) {
    if (tb.empty()) return "";
    std::string out = "Traceback (most recent call last):\n";
    for (std::size_t i = tb.size(); i-- > 0;) {
        const TraceFrame& f = tb[i];
        out += "  File \"" + (f.file.empty() ? std::string("<main>") : f.file) + "\", line " +
               std::to_string(f.line) + ", in " +
               (f.function.empty() ? std::string("<function>") : f.function) + "\n";
    }
    return out;
}

// KiritoError + KiritoThrow live in exceptions.hpp so their inheritance relationship (both derive
// from a common std::exception base, so an embedder can `catch (const std::exception&)` and get
// either) is defined next to the source of truth for the C++/Kirito exception protocol.
// Re-exported here at the bottom of the file so the ~40 sites that just include common.hpp still
// see the classes. Do NOT move it above — SourceSpan / TraceFrame are used by these classes and
// need to be defined by the time exceptions.hpp reaches its class bodies.

// Parse a double from `s` with strtod, not std::stod, whose std::out_of_range on underflow would reject a
// representable tiny value like `5e-324`. Underflow gives the subnormal or zero, overflow gives +-inf
// (as the literal `1e400` and IEEE arithmetic do). Only a non-parse throws (std::invalid_argument), and
// so does strtod's `nan(chars)` extension, which no Kirito text format has. `consumed`, if non-null,
// receives the number of characters parsed, for trailing-garbage checks.
inline double parseDouble(const std::string& s, std::size_t* consumed = nullptr) {
    const char* begin = s.c_str();
    char* end = nullptr;
    double v = std::strtod(begin, &end);
    if (end == begin) throw std::invalid_argument("parseDouble: no conversion");
    if (end > begin && end[-1] == ')') throw std::invalid_argument("parseDouble: nan(...) is not a number");
    if (consumed) *consumed = static_cast<std::size_t>(end - begin);
    return v;
}

// The numeric value of a hex digit (0–15), or -1 if `d` is not a hex digit. The single source of
// truth for hex parsing — reused by the lexer's `\xHH` escape, the parser's f-string escapes, and the
// JSON `\uXXXX` decoder, which each used to hand-roll the same three-range check.
inline int hexDigitValue(char d) {
    if (d >= '0' && d <= '9') return d - '0';
    if (d >= 'a' && d <= 'f') return d - 'a' + 10;
    if (d >= 'A' && d <= 'F') return d - 'A' + 10;
    return -1;
}

// Lowercase hex, no separator — THE single byte->hex encoder: Bytes.hex(), every hash/hmac digest, and
// random.randomhex all share it, so the emitted form can never drift between them. Pairs with
// hexDigitValue (the decoder above).
inline std::string toHexLower(const unsigned char* d, std::size_t n) {
    static const char* hx = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (std::size_t i = 0; i < n; ++i) { out.push_back(hx[d[i] >> 4]); out.push_back(hx[d[i] & 0xF]); }
    return out;
}
inline std::string toHexLower(const std::string& s) {
    return toHexLower(reinterpret_cast<const unsigned char*>(s.data()), s.size());
}

// Decode ONE cooked (non-raw) backslash escape from `src[i]`, where `src[i]` must be the backslash.
// Appends the decoded bytes to `out` and returns the number of source characters consumed (backslash
// + body). On a bad/incomplete escape it consumes nothing, writes a human message to `err`, and
// returns 0 — the CALLER then throws with its own SourceSpan (the lexer's line/col, the parser's f-
// string span), so diagnostics keep their location. THE single source of truth for cooked escapes:
// the plain-string lexer and the f-string literal-part decoder both call this, so `\xHH` (a code
// point emitted as UTF-8, NOT a raw byte) and the bad-escape error can never drift between the two
// spellings again (A01-1/A01-2/A01-3). Supported: \n \t \r \0 \\ \" \' and \xHH.
inline std::size_t decodeCookedEscape(std::string_view src, std::size_t i, std::string& out,
                                      std::string& err) {
    if (i + 1 >= src.size()) { err = "dangling backslash in string"; return 0; }
    char e = src[i + 1];
    if (e == 'x') {
        if (i + 3 >= src.size()) { err = "invalid \\x escape (expected two hex digits)"; return 0; }
        int hi = hexDigitValue(src[i + 2]), lo = hexDigitValue(src[i + 3]);
        if (hi < 0 || lo < 0) { err = "invalid \\x escape (expected hex digit)"; return 0; }
        // A String is a sequence of Unicode CODE POINTS (stored UTF-8), so `\xHH` is U+00HH — emit its
        // UTF-8 encoding (1 byte for HH<0x80, else 2), never a raw high byte (which would merge with
        // following bytes under the code-point layer and mangle the string). Use Bytes for raw bytes.
        int cp = hi * 16 + lo;
        if (cp < 0x80) {
            out.push_back(static_cast<char>(cp));
        } else {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
        return 4;
    }
    char d;
    switch (e) {
        case 'n': d = '\n'; break;
        case 't': d = '\t'; break;
        case 'r': d = '\r'; break;
        case '0': d = '\0'; break;
        case '\\': d = '\\'; break;
        case '"': d = '"'; break;
        case '\'': d = '\''; break;
        default: { err = std::string("invalid escape '\\") + e + "'"; return 0; }
    }
    out.push_back(d);
    return 2;
}

// Round half away from zero (Kirito's documented rounding), computed here rather than by the C library's
// round/llround: mingw-w64's add 0.5 and truncate, which turns 0.49999999999999994 (the largest double
// below one half) into 1. x - trunc(x) is exact in binary floating point, so the comparison with one half
// sees the true fraction. inf and NaN come back unchanged; the sign of zero is kept (round(-0.3) is -0.0).
template <std::floating_point T>
T roundHalfAwayFromZero(T x) {
    const T whole = std::trunc(x);
    return std::fabs(x - whole) >= T(0.5) ? whole + std::copysign(T(1), x) : whole;
}

// Approximate float comparison: |a-b| <= max(relTol*max(|a|,|b|), absTol). NaN is never close; equal
// infinities are close. The single source of truth for the numeric `.compare()` tolerance, shared by
// the runtime's Integer/Float compare and the matrix/complex/tensor modules (defined here, in the
// first-included header, so the stdlib modules — compiled before runtime.hpp — can all reach it).
inline bool floatClose(double a, double b, double relTol, double absTol) {
    if (a == b) return true;                              // exact (covers inf == inf)
    if (std::isnan(a) || std::isnan(b) || std::isinf(a) || std::isinf(b)) return false;
    double diff = std::fabs(a - b);
    return diff <= std::max(relTol * std::max(std::fabs(a), std::fabs(b)), absTol);
}

// A class's identity name is qualified `module:Class` when it is defined in an imported module, and
// bare for the main script / REPL / frozen stdlib / native types. classBareName returns the `Class`
// part — everything after the last ':'. Single source of truth for the qualified-name convention,
// shared by typeMatches (matching) and the (de)serializer (class lookup).
inline std::string_view classBareName(std::string_view qualified) {
    auto pos = qualified.rfind(':');
    return pos == std::string_view::npos ? qualified : qualified.substr(pos + 1);
}

// Upper bound on the size (in elements/bytes) of a single value built by repetition or padding, so a
// hostile or careless count (`"x" * 10**12`, `"".ljust(10**9)`, `b"x" * 10**12`) throws cleanly
// instead of OOMing the host. ~256 MB is far beyond any legitimate scripting use. Single source of
// truth for String/List/Bytes repetition, padding, and `range` — defined here so bytes.hpp (compiled
// before runtime.hpp) shares the exact same cap.
inline constexpr uint64_t kMaxRepeat = 256ull * 1024 * 1024;

// `range` materializes a List, and each element costs ~80 B (a Handle in list->elems + a fresh
// non-interned IntVal + its arena slot) — NOT one byte like String/Bytes repetition. So `range` needs
// its own count cap; borrowing the byte-sized kMaxRepeat would admit a ~21 GB list, defeating the
// documented "range is bounded (throw instead of OOMing)" guarantee. ~32M elements ≈ 2.5 GB.
inline constexpr uint64_t kMaxRangeCount = 32ull * 1024 * 1024;

// The deepest nesting of containers that comparison, stringification and json (parse and dumps) accept:
// one limit, so that a value one of them accepts is never refused by another (json.parse(json.dumps(x))).
// Each of them recurses on the native stack, which the limit keeps far from overflowing.
inline constexpr int kMaxValueNesting = 1000;

// The type names a value of the core or the native modules can have, plus the pseudo-types "Number" and "Iterator"
// (runtime.hpp pseudoTypeMatches): what
// isinstance, a typed catch and an annotation accept besides a class. A NativeClass added later must add its kTypeName
// here, or a type query naming it would be refused as unknown. StopIteration is the one built-in class: it is in no
// module's class registry, so it is named here.
inline bool isBuiltinTypeName(std::string_view name) {
    static constexpr std::string_view kNames[] = {
        "None", "Bool", "Integer", "Float", "Number", "Iterator", "String", "Bytes", "List", "Set", "Dict", "Function",
        "Module", "Class", "Slice", "Ellipsis", "Super", "range", "iterator", "map", "filter", "zip", "enumerate",
        "Environment",
        "Barrier", "BigInt", "Bits", "BitsType", "BytesIO", "Complex", "ComplexMatrix", "DateTime", "Event", "File", "Lock", "Match",
        "Matrix", "NoGradContext", "Queue", "Random", "Regex", "Response", "Semaphore", "Session",
        "Socket", "StdStream", "StopIteration", "Task", "Tensor"};
    return std::find(std::begin(kNames), std::end(kNames), name) != std::end(kNames);
}

}  // namespace kirito

// KiritoError and KiritoThrow — see the note above their placeholder-comment. Included at the
// end so SourceSpan / TraceFrame are already defined, and so the 40+ files that only include
// common.hpp still get both classes through the chain.
#include "exceptions.hpp"    // NOLINT(build/include_order): must follow SourceSpan / TraceFrame

namespace kirito {

// Well-formed UTF-8 check: correct lead/continuation bytes, no overlong encodings, no surrogates, in range. The offset of
// the first byte that starts no valid sequence, or nullopt. Used by decode("utf-8") and by the lexer, so neither a
// decoded String nor a String literal can hold bytes that are not UTF-8 (they would break code-point indexing and len).
inline std::optional<std::size_t> firstInvalidUtf8(std::string_view s) {
    std::size_t i = 0, n = s.size();
    while (i < n) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t len; unsigned cp;
        if (c < 0x80) { ++i; continue; }
        else if ((c >> 5) == 0x6) { len = 2; cp = c & 0x1Fu; }
        else if ((c >> 4) == 0xE) { len = 3; cp = c & 0x0Fu; }
        else if ((c >> 3) == 0x1E) { len = 4; cp = c & 0x07u; }
        else return i;                                      // stray continuation byte or 0xF8+ lead
        if (i + len > n) return i;                          // truncated multibyte sequence
        for (std::size_t k = 1; k < len; ++k) {
            unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc >> 6) != 0x2) return i;                 // not a 10xxxxxx continuation byte
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000))
            return i;                                       // overlong
        if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return i;  // out of range / surrogate
        i += len;
    }
    return std::nullopt;
}

// The one decode-failure message: what `codec` could not decode, where (" at byte N", the offset of the bad byte), and
// why — `'utf-8' codec can't decode Bytes at byte 3: invalid UTF-8 byte sequence`.
inline std::string decodeFailure(std::string_view codec, std::string_view source, std::string_view where,
                                 std::string_view reason) {
    return "'" + std::string(codec) + "' codec can't decode " + std::string(source) + std::string(where) + ": " +
           std::string(reason);
}

// Bytes that must be UTF-8 to become a String's content: they must be well-formed, or later String operations would
// work on bytes that are no characters. `source` names where they came from; `start` is the offset of their first
// byte there, if known (a pipe has none).
inline void requireUtf8(std::string_view bytes, std::string_view source, std::optional<uint64_t> start) {
    const auto bad = firstInvalidUtf8(bytes);
    if (!bad) return;
    const std::string where = start ? " at byte " + std::to_string(*start + *bad)
                                    : " at byte " + std::to_string(*bad) + " of the text read";
    throw KiritoError(decodeFailure("utf-8", source, where, "invalid UTF-8 byte sequence"));
}
// Bytes from outside the program (a text file, standard input, a process's output, an HTTP body, an environment
// variable, a directory listing) as the content of a String.
inline std::string outsideText(std::string bytes, std::string_view source, std::optional<uint64_t> start) {
    requireUtf8(bytes, source, start);
    return bytes;
}

// An error message as text a String can hold, for a `catch` to bind: a message quoting outside data (a corrupt
// serialized class name, say) may hold bytes that are not UTF-8, which are shown as \xhh, as the lexer shows a bad
// byte. Catching an error must not fail on its own message.
inline std::string diagnosticText(std::string_view message) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    std::size_t at = 0;
    while (const auto bad = firstInvalidUtf8(message.substr(at))) {
        const auto byte = static_cast<unsigned char>(message[at + *bad]);
        out.append(message.substr(at, *bad)).append("\\x").append(1, kHex[byte >> 4]).append(1, kHex[byte & 0xF]);
        at += *bad + 1;
    }
    return out.append(message.substr(at));
}

// Bytes of the UTF-8 code point whose lead byte is `lead` (1 for a byte that cannot lead one, so a
// malformed string still advances).
inline std::size_t utf8Width(unsigned char lead) {
    return lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 1;
}
inline bool isUtf8Continuation(char byte) { return (static_cast<unsigned char>(byte) & 0xC0u) == 0x80u; }
// How many continuation bytes the last character of `bytes` still lacks: a read by size can stop inside one.
inline std::size_t utf8MissingTail(std::string_view bytes) {
    std::size_t lead = bytes.size();
    while (lead > 0 && bytes.size() - lead < 4 && isUtf8Continuation(bytes[lead - 1])) --lead;
    if (lead == 0) return 0;
    const std::size_t width = utf8Width(static_cast<unsigned char>(bytes[lead - 1])), have = bytes.size() - lead + 1;
    return width > have ? width - have : 0;
}
inline std::size_t utf8Count(std::string_view bytes) {
    return static_cast<std::size_t>(std::count_if(bytes.begin(), bytes.end(), [](char b) { return !isUtf8Continuation(b); }));
}
// Up to `chars` characters of a byte source, as their bytes, wherever the source's own buffering splits them.
// `readRaw(k)` returns up to k bytes, fewer only at the end. A character takes at least one byte, so asking for as
// many bytes as characters are still wanted never reads past the last one: a pipe or terminal is not drained
// beyond what the caller asked for. Every round gets at least a quarter of what it asks for (a character has at
// most four bytes), so the rounds are O(log chars) and the bytes read O(chars). Bytes that are not UTF-8 stop the
// read early; the caller's check reports them.
template <class ReadRaw>
std::string readUtf8Chars(std::size_t chars, ReadRaw&& readRaw) {
    std::string out;
    std::size_t have = 0;
    while (have < chars) {
        const std::size_t want = chars - have;
        std::string chunk = readRaw(want);
        const bool ended = chunk.size() < want;
        if (const std::size_t missing = utf8MissingTail(chunk); missing > 0) chunk += readRaw(missing);
        have += utf8Count(chunk);
        const bool invalid = firstInvalidUtf8(chunk).has_value();
        out += chunk;
        if (ended || invalid) break;
    }
    return out;
}

// Integer arithmetic is exact or it throws: an Integer is a 64-bit two's-complement number, and a result outside
// that range is an error, never a silent wrap. Code that wants wrapping uses the `bits` module; code that wants
// unbounded numbers uses int.BigInt. These helpers are the one implementation of that rule (SSOT): the
// operators, the VM's fast path, the builtins and the bits module's Integer paths all call them.

// `expression` names the failed operation as the user wrote it, e.g. "9223372036854775807 + 1".
[[noreturn]] inline void throwIntegerOverflow(const std::string& expression) {
    throw KiritoError("integer overflow: " + expression +
                      " is out of the Integer range (use int.BigInt for exact, bits for wrapping arithmetic)");
}
inline std::string binaryText(int64_t a, const char* op, int64_t b) {
    return std::to_string(a) + " " + op + " " + std::to_string(b);
}
// ** binds tighter than unary minus, so a negative base is written in parentheses: -2 ** 64 would mean -(2 ** 64).
inline std::string powerText(int64_t base, int64_t exp) {
    const std::string digits = std::to_string(base);
    return (base < 0 ? "(" + digits + ")" : digits) + " ** " + std::to_string(exp);
}
inline int64_t checkedAdd(int64_t a, int64_t b) {
    int64_t r;
    if (__builtin_add_overflow(a, b, &r)) throwIntegerOverflow(binaryText(a, "+", b));
    return r;
}
inline int64_t checkedSub(int64_t a, int64_t b) {
    int64_t r;
    if (__builtin_sub_overflow(a, b, &r)) throwIntegerOverflow(binaryText(a, "-", b));
    return r;
}
inline int64_t checkedMul(int64_t a, int64_t b) {
    int64_t r;
    if (__builtin_mul_overflow(a, b, &r)) throwIntegerOverflow(binaryText(a, "*", b));
    return r;
}
inline int64_t checkedNeg(int64_t a) {
    if (a == INT64_MIN) throwIntegerOverflow("-(" + std::to_string(a) + ")");
    return -a;
}
inline int64_t checkedAbs(int64_t a) {
    if (a == INT64_MIN) throwIntegerOverflow("abs(" + std::to_string(a) + ")");
    return a < 0 ? -a : a;
}
// Precondition: b != 0 (the caller reports a zero divisor). Rounds toward negative infinity.
inline int64_t checkedFloorDiv(int64_t a, int64_t b) {
    if (a == INT64_MIN && b == -1) throwIntegerOverflow(binaryText(a, "//", b));
    int64_t q = a / b, r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) --q;
    return q;
}
// Precondition: b != 0. The result has the sign of b; it always fits (a % -1 is 0).
inline int64_t floorMod(int64_t a, int64_t b) {
    if (b == -1) return 0;           // a % -1 is 0, and INT64_MIN % -1 would be undefined behaviour in C++
    int64_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) r += b;
    return r;
}
// Precondition: exp >= 0. Square-and-multiply that squares the base only while bits of the exponent remain, so a
// square that is never used cannot report a false overflow. Bases 0, 1 and -1 never overflow and cost O(1).
inline int64_t checkedPow(int64_t base, int64_t exp) {
    if (base == 0) return exp == 0 ? 1 : 0;
    if (base == 1) return 1;
    if (base == -1) return (exp & 1) ? -1 : 1;
    int64_t result = 1, b = base;
    for (int64_t e = exp;;) {
        if ((e & 1) && __builtin_mul_overflow(result, b, &result)) throwIntegerOverflow(powerText(base, exp));
        e >>= 1;
        if (e == 0) return result;
        if (__builtin_mul_overflow(b, b, &b)) throwIntegerOverflow(powerText(base, exp));
    }
}
// An unsigned C++ value as an Integer: exact, or it throws (the C++ API never bit-casts 2**63 and above to negative).
inline int64_t integerFromUnsigned(unsigned long long v) {
    if (v > static_cast<unsigned long long>(INT64_MAX)) throwIntegerOverflow(std::to_string(v));
    return static_cast<int64_t>(v);
}
// Precondition: n >= 0. a * 2**n, exact or it throws: shifting back must give a again.
inline int64_t checkedShl(int64_t a, int64_t n) {
    if (a == 0) return 0;
    if (n >= 64) throwIntegerOverflow("shl(" + std::to_string(a) + ", " + std::to_string(n) + ")");
    const int64_t r = static_cast<int64_t>(static_cast<uint64_t>(a) << n);
    if ((r >> n) != a) throwIntegerOverflow("shl(" + std::to_string(a) + ", " + std::to_string(n) + ")");
    return r;
}

}  // namespace kirito

#endif
