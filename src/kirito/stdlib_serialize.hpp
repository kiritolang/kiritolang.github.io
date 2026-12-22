#ifndef KIRITO_STDLIB_SERIALIZE_HPP
#define KIRITO_STDLIB_SERIALIZE_HPP

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "native.hpp"
#include "stdlib_serde.hpp"

namespace kirito {

// The `serialize` module: human-readable TEXT serialization of an object graph, preserving shared
// references and cycles. The graph walk and reconstruction are shared with the binary `dump` module
// via serde::flatten / serde::rebuild (stdlib_serde.hpp); this file is only the text codec — how a
// serde::Node table is written to / read from a whitespace-tokenized string.
//
// Format: "KSER2 <count> " then one record per object, then the root id. Each record is a one-letter
// tag and payload: N | B <0|1> | I <int> | F <float> | S <len> <bytes> | L <count> <id…> |
// D <pairs> <key-id val-id …> | T <count> <id…> | O, P, Q (instances) | U <len> <source> <len> <name>
// <pairs> <name-id val-id …> (a function) | C (a class) | M (a module) | Y <len> <text> (Bytes: the
// latin-1 reading of the bytes, so the blob stays a valid String). "KSER1" blobs are still read: their
// U record has no name and their Bytes are a Q record whose state is that latin-1 String.
namespace serial {

inline char tagLetter(serde::Tag t) {
    switch (t) {
        case serde::Tag::None: { return 'N'; } break;
        case serde::Tag::Bool: { return 'B'; } break;
        case serde::Tag::Integer: { return 'I'; } break;
        case serde::Tag::Float: { return 'F'; } break;
        case serde::Tag::String: { return 'S'; } break;
        case serde::Tag::List: { return 'L'; } break;
        case serde::Tag::Dict: { return 'D'; } break;
        case serde::Tag::Set: { return 'T'; } break;
        case serde::Tag::Object: { return 'O'; } break;
        case serde::Tag::Stateful: { return 'P'; } break;
        case serde::Tag::Function: { return 'U'; } break;
        case serde::Tag::Class: { return 'C'; } break;
        case serde::Tag::Module: { return 'M'; } break;
        case serde::Tag::Bytes: { return 'Y'; } break;
    }
    return '?';
}

inline std::string encode(const std::vector<serde::Node>& nodes, uint32_t rootId) {
    std::ostringstream out;
    out << "KSER2 " << nodes.size() << " ";
    for (const serde::Node& n : nodes) {
        out << (n.native ? 'Q' : tagLetter(n.tag)) << " ";
        switch (n.tag) {
            case serde::Tag::None: { break; } break;
            case serde::Tag::Bool: { out << (n.b ? 1 : 0) << " "; } break;
            case serde::Tag::Integer: { out << n.i << " "; } break;
            // Shortest round-tripping text via the single shared formatter (floatToRoundtrip, also used
            // by json) — one source of truth for "a float that survives a serialize/parse cycle", and
            // more compact than the old fixed %.17g (3.14 not 3.1400000000000001). The F tag makes the
            // value's type explicit, so no disambiguating decimal point is required.
            case serde::Tag::Float: { out << floatToRoundtrip(n.f) << " "; } break;
            case serde::Tag::String: { out << n.s.size() << " " << n.s << " "; } break;
            case serde::Tag::List:
            case serde::Tag::Set: {
                out << n.links.size() << " ";
                for (uint32_t id : n.links) out << id << " ";
            } break;
            case serde::Tag::Dict: {
                out << (n.links.size() / 2) << " ";
                for (uint32_t id : n.links) out << id << " ";
            } break;
            case serde::Tag::Object: {  // class name, then key/val id pairs (like a Dict)
                out << n.s.size() << " " << n.s << " " << (n.links.size() / 2) << " ";
                for (uint32_t id : n.links) out << id << " ";
            } break;
            case serde::Tag::Stateful: {  // class name, then the single state id
                out << n.s.size() << " " << n.s << " " << (n.links.empty() ? 0 : n.links[0]) << " ";
            } break;
            case serde::Tag::Function: {  // source text and name (length-prefixed), then free-var id pairs
                out << n.s.size() << " " << n.s << " " << n.s2.size() << " " << n.s2 << " " << (n.links.size() / 2) << " ";
                for (uint32_t id : n.links) out << id << " ";
            } break;
            case serde::Tag::Class: {  // source, class name, eager count, then free-var id pairs
                out << n.s.size() << " " << n.s << " " << n.s2.size() << " " << n.s2 << " "
                    << n.i << " " << (n.links.size() / 2) << " ";
                for (uint32_t id : n.links) out << id << " ";
            } break;
            case serde::Tag::Module: {  // module import name
                out << n.s.size() << " " << n.s << " ";
            } break;
            case serde::Tag::Bytes: {
                const std::string text = bytesutil::decode(n.s, "latin-1");
                out << text.size() << " " << text << " ";
            } break;
        }
    }
    out << rootId;
    return out.str();
}

// Tokenizing reader over the text format.
class TextReader {
public:
    explicit TextReader(const std::string& s) : s_(s) {}

    std::pair<std::vector<serde::Node>, uint32_t> decode() {
        const std::string header = token();
        if (header != "KSER2" && header != "KSER1") throw KiritoError("bad serialization header");
        const bool current = header == "KSER2";
        int64_t n = toInt(token());
        if (n < 0 || static_cast<std::size_t>(n) > s_.size())
            throw KiritoError("corrupt serialized data: bad object count");
        // Grow incrementally rather than sizing to the untrusted `n` (a Node is ~80 B, min record a few
        // B) so a modest hostile blob can't force a multi-GB zeroed pre-allocation.
        std::vector<serde::Node> nodes;
        nodes.reserve(std::min<std::size_t>(static_cast<std::size_t>(n), std::size_t{1} << 16));
        for (int64_t idx = 0; idx < n; ++idx) {
            nodes.emplace_back();
            serde::Node& nd = nodes.back();
            std::string t = token();
            // Tags are single chars — dispatch on t[0] (mirrors dump's numeric-tag switch).
            if (t.size() != 1) throw KiritoError("bad serialization tag '" + t + "'");
            switch (t[0]) {
                case 'N': { nd.tag = serde::Tag::None; } break;
                case 'B': { nd.tag = serde::Tag::Bool; nd.b = toInt(token()) != 0; } break;
                case 'I': { nd.tag = serde::Tag::Integer; nd.i = toInt(token()); } break;
                case 'F': { nd.tag = serde::Tag::Float; nd.f = parseDouble(token()); } break;   // parseDouble: subnormals don't trap
                case 'S': { nd.tag = serde::Tag::String; int64_t len = countToken(); nd.s = rawBytes(len); } break;
                case 'L': { nd.tag = serde::Tag::List; readIds(nd.links); } break;
                case 'T': { nd.tag = serde::Tag::Set; readIds(nd.links); } break;
                case 'D': {
                    nd.tag = serde::Tag::Dict;
                    int64_t pairs = countToken();
                    for (int64_t k = 0; k < pairs * 2; ++k) nd.links.push_back(toId(token()));
                } break;
                case 'O': {
                    nd.tag = serde::Tag::Object;
                    int64_t len = countToken();
                    nd.s = rawBytes(len);
                    int64_t pairs = countToken();
                    for (int64_t k = 0; k < pairs * 2; ++k) nd.links.push_back(toId(token()));
                } break;
                case 'P':
                case 'Q': {
                    nd.tag = serde::Tag::Stateful;
                    nd.native = t[0] == 'Q';
                    int64_t len = countToken();
                    nd.s = rawBytes(len);
                    nd.links.push_back(toId(token()));
                } break;
                case 'U': {
                    nd.tag = serde::Tag::Function;
                    int64_t len = countToken();
                    nd.s = rawBytes(len);
                    if (current) nd.s2 = rawBytes(countToken());
                    int64_t pairs = countToken();
                    for (int64_t k = 0; k < pairs * 2; ++k) nd.links.push_back(toId(token()));
                } break;
                case 'C': {
                    nd.tag = serde::Tag::Class;
                    int64_t slen = countToken();
                    nd.s = rawBytes(slen);
                    int64_t nlen = countToken();
                    nd.s2 = rawBytes(nlen);
                    nd.i = toInt(token());
                    int64_t pairs = countToken();
                    for (int64_t k = 0; k < pairs * 2; ++k) nd.links.push_back(toId(token()));
                } break;
                case 'M': {
                    nd.tag = serde::Tag::Module;
                    int64_t len = countToken();
                    nd.s = rawBytes(len);
                } break;
                case 'Y': {
                    if (!current) throw KiritoError("bad serialization tag '" + t + "'");
                    nd.tag = serde::Tag::Bytes;
                    nd.s = latin1Bytes(rawBytes(countToken()));
                } break;
                default: { throw KiritoError("bad serialization tag '" + t + "'"); } break;
            }
        }
        uint32_t rootId = toId(token());
        while (pos_ < s_.size() && s_[pos_] == ' ') ++pos_;   // trailing spaces are fine
        if (pos_ != s_.size()) throw KiritoError("trailing data after serialized root (corrupt or concatenated blob)");
        return {std::move(nodes), rootId};
    }

private:
    // Parse a WHOLE token as an integer, rejecting trailing junk. std::stol/stoll/stoul stop at the
    // first non-digit and silently ignore the rest ("1zzz" -> 1, "0XYZ" -> 0), which would let garbage
    // glued directly onto a numeric token (no separating space) slip past the trailing-data guard —
    // accepting a corrupt/concatenated blob. Requiring the entire token to be consumed closes that hole.
    void requireWhole(const std::string& t, std::size_t p) {
        if (p != t.size()) throw KiritoError("corrupt serialized data: trailing characters in number '" + t + "'");
    }
    // One width on every platform: `long` is 32-bit on Windows and on 32-bit Linux.
    int64_t toInt(const std::string& t) { std::size_t p = 0; int64_t v = std::stoll(t, &p); requireWhole(t, p); return v; }
    // An object id. One that does not fit saturates, so the range checks on ids reject it rather than a
    // truncated value quietly naming another object.
    uint32_t toId(const std::string& t) {
        const int64_t v = toInt(t);
        return v < 0 || v > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(v);
    }

    // A non-negative element/pair count from untrusted text, bounded by the blob length (you cannot have
    // more elements than bytes), so `count*2`/loops can't overflow and a crafted huge/negative count
    // throws cleanly instead of looping wild or signed-overflowing (UB). 64-bit, so no blob length
    // can be narrowed on the way to the s_.size() bound it is checked against.
    int64_t countToken() {
        int64_t v = toInt(token());
        if (v < 0 || v > static_cast<int64_t>(s_.size())) throw KiritoError("corrupt serialized data: bad count");
        return v;
    }
    void readIds(std::vector<uint32_t>& out) {
        int64_t c = countToken();
        for (int64_t k = 0; k < c; ++k) out.push_back(toId(token()));
    }
    std::string token() {
        while (pos_ < s_.size() && s_[pos_] == ' ') ++pos_;
        std::size_t start = pos_;
        while (pos_ < s_.size() && s_[pos_] != ' ') ++pos_;
        if (start == pos_) throw KiritoError("unexpected end of serialized data");
        return s_.substr(start, pos_ - start);
    }
    // A Y record's text back to its bytes; a code point above U+00FF cannot come from the writer.
    static std::string latin1Bytes(const std::string& text) {
        for (std::size_t st : utf8Starts(text))
            if (utf8DecodeAt(text, st) > 0xFF)
                throw KiritoError("corrupt serialized data: a Bytes record holds a character above U+00FF");
        return bytesutil::encode(text, "latin-1");
    }
    std::string rawBytes(int64_t len) {
        if (len < 0) throw KiritoError("corrupt serialized data: bad string length");
        if (pos_ < s_.size() && s_[pos_] == ' ') ++pos_;  // single separator
        if (toSize(len) > s_.size() - pos_) throw KiritoError("truncated string");
        std::string out = s_.substr(pos_, static_cast<std::size_t>(len));
        pos_ += static_cast<std::size_t>(len);
        return out;
    }

    const std::string& s_;
    std::size_t pos_ = 0;
};

inline std::string dumps(KiritoVM& vm, Handle root) {
    auto [nodes, rootId] = serde::flatten(vm, root, "serialize");
    return encode(nodes, rootId);
}

inline Handle loads(KiritoVM& vm, const std::string& text) {
    try {
        auto [nodes, rootId] = TextReader(text).decode();
        return serde::rebuild(vm, nodes, rootId);
    } catch (const KiritoThrow&) {
        throw;  // a diagnostic, or a value thrown by _setstate_ (or a class body) while rebuilding: keep it
    } catch (const std::exception& e) {
        // stol/stod on a malformed token, etc. -> a clean Kirito error, never an escape. std::stoi/stol/
        // stoll/stod set what() to just the function name ("stoi"); translate that to a readable message.
        std::string w = e.what();
        if (w == "stoi" || w == "stol" || w == "stoll" || w == "stoul" || w == "stod" || w == "stoull")
            w = "malformed number";
        throw KiritoError("corrupt serialized data: " + w);
    }
}

}  // namespace serial

class SerializeModule : public NativeModule {
public:
    std::string name() const override { return "serialize"; }
    void setup(ModuleBuilder& m) override {
        m.fn("dumps", {{"value"}}, "String", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, serial::dumps(vm, Args(vm, a, "dumps")[0]));
        });
        m.fn("loads", {{"text", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return serial::loads(vm, Args(vm, a, "loads")[0].asStringRef("loads text"));
        });
        m.fn("save", {{"value"}, {"path", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "save");
            const std::string blob = serial::dumps(vm, args[0]);   // first: a failure must not empty the file
            serde::saveBlob(args[1].asStringRef("save path"), blob);
            return Value::None(vm);
        });
        m.fn("load", {{"path", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return serial::loads(vm, serde::loadBlob(Args(vm, a, "load")[0].asStringRef("load path")));
        });
    }
};

}  // namespace kirito

#endif
