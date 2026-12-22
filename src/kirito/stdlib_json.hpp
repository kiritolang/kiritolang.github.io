#ifndef KIRITO_STDLIB_JSON_HPP
#define KIRITO_STDLIB_JSON_HPP

#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "fum/unordered_set.hpp"
#include "builtins.hpp"
#include "collections.hpp"
#include "native.hpp"

namespace kirito {

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

// JSON support. parse() turns JSON text into native Kirito values — objects become Dicts (so a
// parsed JSON object *is* a Dict), arrays become Lists, and primitives the obvious scalars.
// stringify() does the reverse.
namespace json {

class Parser {
public:
    Parser(KiritoVM& vm, const std::string& src, RootScope& roots) : vm_(vm), s_(src), roots_(roots) {}

    Handle parse() {
        skipWs();
        Handle v = value();
        skipWs();
        if (pos_ != s_.size()) fail("trailing characters after JSON value", pos_);
        return v;
    }

private:
    // Every parse error names where it is, counting bytes of the UTF-8 text from 0: `JSON parse error: <what> at
    // byte <n>`.
    [[noreturn]] void fail(const std::string& what, std::size_t at) const {
        throw KiritoError("JSON parse error: " + what + " at byte " + std::to_string(at));
    }
    // The character that starts at `at`, quoted; a control character, which would not show, as U+XXXX.
    std::string characterAt(std::size_t at) const {
        const unsigned char c = static_cast<unsigned char>(s_[at]);
        if (c < 0x20 || c == 0x7F) {
            static const char* hex = "0123456789ABCDEF";
            return std::string("U+00") + hex[c >> 4] + hex[c & 0xF];
        }
        std::size_t end = at + 1;
        while (end < s_.size() && (static_cast<unsigned char>(s_[end]) & 0xC0) == 0x80) ++end;   // the whole UTF-8 character
        return "'" + s_.substr(at, end - at) + "'";
    }
    void skipWs() { while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_; }
    char peek() { return pos_ < s_.size() ? s_[pos_] : '\0'; }
    bool match(const char* lit) {
        std::size_t n = std::char_traits<char>::length(lit);
        if (s_.compare(pos_, n, lit) == 0) { pos_ += n; return true; }
        return false;
    }

    // Recursion-depth guard: deeply-nested JSON ([[[[...]]]]) must throw, not overflow the C++ stack.
    struct DepthGuard {
        int& d;
        DepthGuard(int& depth, const Parser& p) : d(depth) {
            if (++d > kMaxValueNesting) { --d; p.fail("nesting too deep", p.pos_); }
        }
        ~DepthGuard() { --d; }
    };

    Handle value() {
        skipWs();
        char c = peek();
        if (c == '{') return object();
        if (c == '[') return array();
        if (c == '"') return roots_.add(vm_.makeString(string()));
        if (c == 't') { if (match("true")) return vm_.makeBool(true); fail("invalid literal", pos_); }
        if (c == 'f') { if (match("false")) return vm_.makeBool(false); fail("invalid literal", pos_); }
        if (c == 'n') { if (match("null")) return vm_.none(); fail("invalid literal", pos_); }
        // Non-finite floats (and what dumps emits): NaN / Infinity / -Infinity.
        if (c == 'N') { if (match("NaN")) return roots_.add(vm_.makeFloat(std::nan(""))); fail("invalid literal", pos_); }
        if (c == 'I') { if (match("Infinity")) return roots_.add(vm_.makeFloat(HUGE_VAL)); fail("invalid literal", pos_); }
        if (c == '-' && s_.compare(pos_, 9, "-Infinity") == 0) { pos_ += 9; return roots_.add(vm_.makeFloat(-HUGE_VAL)); }
        if (c == '-' || (c >= '0' && c <= '9')) return number();
        if (pos_ >= s_.size()) fail("unexpected end of input", pos_);
        fail("unexpected character " + characterAt(pos_), pos_);
    }

    Handle object() {
        DepthGuard g(depth_, *this);
        ++pos_;  // {
        auto dict = std::make_unique<DictVal>();
        Handle h = roots_.add(vm_.alloc(std::move(dict)));
        auto& d = static_cast<DictVal&>(vm_.arena().deref(h));
        skipWs();
        if (peek() == '}') { ++pos_; return h; }
        while (true) {
            skipWs();
            if (peek() != '"') fail("expected string key", pos_);
            Handle key = roots_.add(vm_.makeString(string()));
            skipWs();
            if (peek() != ':') fail("expected ':'", pos_);
            ++pos_;
            Handle val = value();
            d.set(vm_.arena(), key, val);
            skipWs();
            if (peek() == ',') { ++pos_; continue; }
            if (peek() == '}') { ++pos_; break; }
            fail("expected ',' or '}'", pos_);
        }
        return h;
    }

    Handle array() {
        DepthGuard g(depth_, *this);
        ++pos_;  // [
        auto list = std::make_unique<ListVal>();
        Handle h = roots_.add(vm_.alloc(std::move(list)));
        auto& l = static_cast<ListVal&>(vm_.arena().deref(h));
        skipWs();
        if (peek() == ']') { ++pos_; return h; }
        while (true) {
            // Barriered append, like object()'s d.set() below. The raw elems.push_back this replaces
            // skipped the write barrier: `l` is rooted across the recursive value() call, so a
            // collection can PROMOTE it, and an old list silently gaining a young element is never
            // enrolled in the remembered set — the next minor then frees a nested array that is
            // still perfectly reachable. (v1.15 A19-2: json.loads("[1, [2]]") lost its inner list.)
            l.append(vm_.arena(), value());
            skipWs();
            if (peek() == ',') { ++pos_; continue; }
            if (peek() == ']') { ++pos_; break; }
            fail("expected ',' or ']'", pos_);
        }
        return h;
    }

    std::string string() {
        const std::size_t opening = pos_;
        ++pos_;  // opening quote
        std::string out;
        while (pos_ < s_.size() && s_[pos_] != '"') {
            char c = s_[pos_++];
            if (c == '\\') {
                const std::size_t escape = pos_ - 1;
                if (pos_ >= s_.size()) fail("bad escape", escape);
                char e = s_[pos_++];
                switch (e) {
                    case '"': { out += '"'; } break;
                    case '\\': { out += '\\'; } break;
                    case '/': { out += '/'; } break;
                    case 'n': { out += '\n'; } break;
                    case 't': { out += '\t'; } break;
                    case 'r': { out += '\r'; } break;
                    case 'b': { out += '\b'; } break;
                    case 'f': { out += '\f'; } break;
                    case 'u': {
                        unsigned cp = readHex4(escape);
                        // Combine a UTF-16 surrogate pair (😀) into one astral code point.
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 1 < s_.size() &&
                            s_[pos_] == '\\' && s_[pos_ + 1] == 'u') {
                            pos_ += 2;
                            unsigned lo = readHex4(pos_ - 2);
                            if (lo >= 0xDC00 && lo <= 0xDFFF)
                                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            else pos_ -= 6;   // not a low surrogate: rewind the speculatively-read \uXXXX so
                                              // the lone high surrogate below is U+FFFD-substituted (the code's
                                              // own unpaired-surrogate rule) and the next escape re-parses —
                                              // matching the identical input spelled with a literal char.
                        }
                        // An UNPAIRED surrogate (a lone \uD800 high, or a lone low) is not a valid code
                        // point and would encode to invalid UTF-8; substitute U+FFFD (like browsers /
                        // WHATWG) so the decoded String is always well-formed UTF-8.
                        if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
                        utf8Encode(cp, out);  // shared encoder (builtins.hpp), 4-byte-capable
                    } break;
                    default: { fail("bad escape", escape); } break;
                }
            } else {
                out += c;
            }
        }
        if (pos_ >= s_.size()) fail("unterminated string", opening);
        ++pos_;  // closing quote
        return out;
    }

    // Read exactly four hex digits at pos_ (advancing past them) into a code-point value. `escape` is where its
    // backslash is, for the error.
    unsigned readHex4(std::size_t escape) {
        if (pos_ + 4 > s_.size()) fail("bad \\u escape", escape);
        unsigned cp = 0;
        for (int k = 0; k < 4; ++k) {
            char d = s_[pos_ + k];
            int v = hexDigitValue(d);
            if (v < 0) fail("invalid \\u escape (expected hex digits)", escape);
            cp = cp * 16 + static_cast<unsigned>(v);
        }
        pos_ += 4;
        return cp;
    }

    Handle number() {
        std::size_t start = pos_;
        bool isFloat = false;
        if (peek() == '-') ++pos_;
        // Leniency stops at the integer part: `.5` is no number, so neither is `-.5`.
        if (!std::isdigit(static_cast<unsigned char>(peek()))) fail("invalid number", start);
        // The number scan is intentionally LENIENT vs strict RFC 8259 (a leading zero, a trailing
        // dot, an empty exponent all parse) — a deliberate, regression-guarded design choice pinned
        // by deep_serialization.ki. Do NOT tighten this to the strict grammar without updating that
        // test and the design intent.
        while (pos_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[pos_])))) ++pos_;
        if (peek() == '.') { isFloat = true; ++pos_; while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_; }
        if (peek() == 'e' || peek() == 'E') { isFloat = true; ++pos_; if (peek() == '+' || peek() == '-') ++pos_; while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_; }
        std::string tok = s_.substr(start, pos_ - start);
        if (tok.empty() || tok == "-") fail("invalid number", start);
        try {
            if (isFloat) return roots_.add(vm_.makeFloat(parseDouble(tok)));
            return vm_.makeInt(static_cast<int64_t>(std::stoll(tok)));
        } catch (const std::out_of_range&) {
            // An integer too large for int64 -> widen to Float (mirroring dynamic languages); a double
            // overflow is infinity.
            return roots_.add(vm_.makeFloat(parseDouble(tok)));
        } catch (const std::invalid_argument&) {
            fail("invalid number", start);
        }
    }

    KiritoVM& vm_;
    const std::string& s_;
    RootScope& roots_;
    std::size_t pos_ = 0;
    int depth_ = 0;
};

inline void escapeString(const std::string& s, std::string& out) {
    out += '"';
    for (char c : s) {
        switch (c) {
            case '"': { out += "\\\""; } break;
            case '\\': { out += "\\\\"; } break;
            case '\n': { out += "\\n"; } break;
            case '\t': { out += "\\t"; } break;
            case '\r': { out += "\\r"; } break;
            case '\b': { out += "\\b"; } break;
            case '\f': { out += "\\f"; } break;
            default: {
                // JSON requires control characters U+0000..U+001F to be \u-escaped; emitting them
                // raw produces invalid JSON (a NUL/0x01/... in the output). Other bytes (incl. UTF-8
                // continuation bytes) pass through unchanged.
                if (static_cast<unsigned char>(c) < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[(static_cast<unsigned char>(c) >> 4) & 0xF];
                    out += hex[static_cast<unsigned char>(c) & 0xF];
                } else {
                    out += c;
                }
            } break;
        }
    }
    out += '"';
}

// JSON-canonical text for a dict key (object keys must be strings). Bool/None keys use JSON's
// `true`/`false`/`null` (not Kirito's `"True"`/`"None"`, which would not round-trip); other non-string
// scalars use their str() text. (Non-string keys already sit outside strict JSON, but at least emit
// the canonical tokens so a Bool/None key is valid JSON.)
inline std::string keyText(KiritoVM& vm, Handle k) {
    const Object& ko = vm.arena().deref(k);
    if (ko.kind() == ValueKind::Bool) return static_cast<const BoolVal&>(ko).value() ? "true" : "false";
    if (ko.kind() == ValueKind::None) return "null";
    return vm.stringify(k);
}

// JSON float text. Finite values use the SHORTEST round-tripping form (so dumps->loads recovers the
// exact double — important now that Float == is exact; the lossy display %.15g would not survive the
// cycle). Non-finite values use the spelling (NaN / Infinity / -Infinity) which our
// parser accepts back (plain lowercase nan/inf would be rejected by JSON readers, including ours).
inline std::string jsonFloat(double d) {
    if (std::isnan(d)) return "NaN";
    if (std::isinf(d)) return d < 0 ? "-Infinity" : "Infinity";
    return floatToRoundtrip(d);
}

// Append the JSON text of `h` to `out`, with `indent` spaces per nesting level (0: all on one line).
// `active` holds the containers being written, outermost first.
inline void write(KiritoVM& vm, Handle h, std::string& out, fum::unordered_set<const Object*>& active, int indent = 0) {
    const Object& o = vm.arena().deref(h);
    switch (o.kind()) {
        case ValueKind::None: { out += "null"; return; } break;
        case ValueKind::Bool: { out += static_cast<const BoolVal&>(o).value() ? "true" : "false"; return; } break;
        case ValueKind::Integer: { out += std::to_string(static_cast<const IntVal&>(o).value()); return; } break;
        case ValueKind::Float: { out += jsonFloat(static_cast<const FloatVal&>(o).value()); return; } break;
        case ValueKind::String: { escapeString(static_cast<const StrVal&>(o).value(), out); return; } break;
        case ValueKind::List: case ValueKind::Array: case ValueKind::Dict: break;
        default: throw KiritoError("cannot serialize '" + o.typeName() + "' to JSON");
    }
    if (active.count(&o)) throw KiritoError("cannot serialize a cyclic structure to JSON");
    // `active` holds the ancestors only, so `o` is at depth active.size() + 1.
    if (active.size() >= static_cast<std::size_t>(kMaxValueNesting)) throw KiritoError("structure too deeply nested to serialize to JSON");
    const bool dict = o.kind() == ValueKind::Dict;
    // The text of a key is Kirito code (_str_) that may change any container of the graph, so write a
    // rooted snapshot of this one (a Dict gives key0, val0, key1, ...).
    RootScope roots(vm);
    std::vector<Handle> members;
    o.children(members);
    roots.addAll(members);
    // Distinct keys may have the same text (1 and "1"), and JSON would keep only one of the values.
    // Strings alone cannot collide, so only a Dict with other keys pays for the check.
    bool mixedKeys = false;
    for (std::size_t i = 0; dict && i < members.size(); i += 2)
        mixedKeys = mixedKeys || vm.arena().deref(members[i]).kind() != ValueKind::String;
    fum::unordered_set<std::string> seen;
    auto newLine = [&] {
        if (indent > 0) out.append(1, '\n').append(active.size() * static_cast<std::size_t>(indent), ' ');
    };

    active.insert(&o);
    out += dict ? '{' : '[';
    for (std::size_t i = 0; i < members.size(); ++i) {
        if (i) out += indent > 0 ? "," : ", ";
        newLine();
        if (dict) {
            const std::string key = keyText(vm, members[i++]);
            if (mixedKeys && !seen.insert(key).second)
                throw KiritoError("cannot serialize a Dict to JSON: two keys have the text '" + key + "'");
            escapeString(key, out);
            out += ": ";
        }
        write(vm, members[i], out, active, indent);
    }
    active.erase(&o);
    if (!members.empty()) newLine();
    out += dict ? '}' : ']';
}

}  // namespace json

class JsonModule : public NativeModule {
public:
    std::string name() const override { return "json"; }
    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();
        m.fn("parse", {{"text", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            RootScope roots(vm);
            json::Parser p(vm, Args(vm, a, "json.parse")[0].asStringRef("json.parse text"), roots);
            return p.parse();
        });
        m.fn("stringify", {{"value"}, {"indent", "Integer", vm.makeInt(0)}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // stringify(value[, indent]): compact by default; pretty-printed with `indent` spaces.
            Args args(vm, a, "json.stringify");
            // A huge indent would run out of memory with a raw allocator error: cap it with a clear message.
            int64_t indent64 = args.size() > 1 ? args[1].asInt("json.stringify indent") : 0;
            if (indent64 < 0) throw KiritoError("json.stringify: indent must be non-negative, got " + std::to_string(indent64));
            if (indent64 > 100) throw KiritoError("json.stringify: indent too large (maximum 100)");
            int indent = static_cast<int>(indent64);
            std::string out;
            fum::unordered_set<const Object*> active;
            json::write(vm, args[0], out, active, indent);
            return Value(vm, std::move(out));
        });
        // Convenience aliases.
        m.alias("loads", "parse");
        m.alias("dumps", "stringify");
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
