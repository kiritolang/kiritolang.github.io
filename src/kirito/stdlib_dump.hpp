#ifndef KIRITO_STDLIB_DUMP_HPP
#define KIRITO_STDLIB_DUMP_HPP

#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "bytes.hpp"
#include "native.hpp"
#include "stdlib_serde.hpp"

namespace kirito {

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

// The `dump` module: compact BINARY serialization that preserves shared references and cycles (like
// a portable `pickle`). `dumps(value)` returns the blob as `Bytes`; `loads(bytes)` reconstructs the
// graph. The graph walk and reconstruction are shared with the text `serialize` module via
// serde::flatten / serde::rebuild (stdlib_serde.hpp); this file is only the binary codec.
//
// Wire format (little-endian): magic "KDMP" (4 bytes), version u8 = 2, u32 objectCount, then
// objectCount records each `u8 tag + payload` (tags match serde::Tag: 0 None, 1 Bool u8, 2 Integer
// i64, 3 Float f64-bits, 4 String u32 len + bytes, 5 List u32 count + ids, 6 Dict u32 count + (k,v)
// id pairs, 7 Set u32 count + ids, 8 Object [user class] u32 nameLen + name + u32 count + (k,v) id
// pairs, 9 Stateful [_getstate_-based user class] u32 nameLen + name + single state id, 13 the same for
// a native type [serde::Node::native], 10 Function u32 len + source + u32 len + name + u32 count +
// (name,value) id pairs, 11 Class, 12 Module, 14 Bytes u32 len + raw bytes), then u32 rootId.
// Version 1 (still read) differs only in that a Function record has no name and Bytes travel as a
// native Stateful whose state is the latin-1 String of the bytes.
namespace dumpfmt {

inline constexpr uint8_t kNativeStatefulTag = 13;
inline constexpr uint8_t kVersion = 2;
inline constexpr uint8_t kVersionWithoutNamesOrBytes = 1;

inline void putU8(std::string& b, uint8_t v) { b.push_back(static_cast<char>(v)); }
inline void putU32(std::string& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
}
// A length or count field: the format stores 32 bits, so a larger value is refused rather than written
// truncated (which would silently corrupt the dump).
inline void putLen(std::string& b, uint64_t n, const char* what) {
    if (n > UINT32_MAX)
        throw KiritoError(std::string("cannot dump: ") + what + " is too large for the format (" +
                          std::to_string(n) + ", at most " + std::to_string(UINT32_MAX) + ")");
    putU32(b, static_cast<uint32_t>(n));
}
inline void putI64(std::string& b, int64_t v) {
    uint64_t u = static_cast<uint64_t>(v);
    for (int i = 0; i < 8; ++i) b.push_back(static_cast<char>((u >> (8 * i)) & 0xFF));
}
inline void putF64(std::string& b, double d) {
    uint64_t u;
    std::memcpy(&u, &d, sizeof(u));
    for (int i = 0; i < 8; ++i) b.push_back(static_cast<char>((u >> (8 * i)) & 0xFF));
}

class Reader {
public:
    explicit Reader(const std::string& s) : s_(s) {}
    uint8_t u8() { need(1); return static_cast<uint8_t>(s_[pos_++]); }
    uint32_t u32() {
        need(4);
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(static_cast<uint8_t>(s_[pos_++])) << (8 * i);
        return v;
    }
    int64_t i64() {
        need(8);
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(static_cast<uint8_t>(s_[pos_++])) << (8 * i);
        return static_cast<int64_t>(v);
    }
    double f64() {
        uint64_t u = static_cast<uint64_t>(i64());
        double d;
        std::memcpy(&d, &u, sizeof(d));
        return d;
    }
    std::string bytes(uint32_t n) {
        need(n);
        std::string out = s_.substr(pos_, n);
        pos_ += n;
        return out;
    }
    void expect(const char* magic, std::size_t n) {
        need(n);
        if (s_.compare(pos_, n, magic, n) != 0) throw KiritoError("bad dump header");
        pos_ += n;
    }
    bool atEnd() const { return pos_ == s_.size(); }   // all input consumed?

private:
    // `pos_ <= s_.size()` always, so the subtraction cannot wrap; `pos_ + n` could, on 32 bits, for a length
    // field of up to 2^32 - 1 (it then passed, and the read moved the position back).
    void need(std::size_t n) { if (n > s_.size() - pos_) throw KiritoError("truncated dump data"); }
    const std::string& s_;
    std::size_t pos_ = 0;
};

inline std::string encode(const std::vector<serde::Node>& nodes, uint32_t rootId) {
    std::string b;
    b.append("KDMP");
    putU8(b, kVersion);
    putLen(b, nodes.size(), "the number of values");
    for (const serde::Node& n : nodes) {
        putU8(b, n.native ? kNativeStatefulTag : static_cast<uint8_t>(n.tag));
        switch (n.tag) {
            case serde::Tag::None: { break; } break;
            case serde::Tag::Bool: { putU8(b, n.b ? 1 : 0); } break;
            case serde::Tag::Integer: { putI64(b, n.i); } break;
            case serde::Tag::Float: { putF64(b, n.f); } break;
            case serde::Tag::String:
            case serde::Tag::Bytes: { putLen(b, n.s.size(), "a String or Bytes length"); b.append(n.s); } break;
            case serde::Tag::List:
            case serde::Tag::Set: {
                putLen(b, n.links.size(), "a List or Set size");
                for (uint32_t id : n.links) putU32(b, id);
            } break;
            case serde::Tag::Dict: {
                putLen(b, n.links.size() / 2, "a Dict or attribute count");
                for (uint32_t id : n.links) putU32(b, id);
            } break;
            case serde::Tag::Object: {  // class name + key/val id pairs
                putLen(b, n.s.size(), "a name or source length"); b.append(n.s);
                putLen(b, n.links.size() / 2, "a Dict or attribute count");
                for (uint32_t id : n.links) putU32(b, id);
            } break;
            case serde::Tag::Stateful: {  // class name + single state id
                putLen(b, n.s.size(), "a name or source length"); b.append(n.s);
                putU32(b, n.links.empty() ? 0u : n.links[0]);
            } break;
            case serde::Tag::Function: {  // source text + name + free-variable (name,value) id pairs
                putLen(b, n.s.size(), "a name or source length"); b.append(n.s);
                putLen(b, n.s2.size(), "a name length"); b.append(n.s2);
                putLen(b, n.links.size() / 2, "a variable count");
                for (uint32_t id : n.links) putU32(b, id);
            } break;
            case serde::Tag::Class: {  // source + class name + eager count + free-variable id pairs
                putLen(b, n.s.size(), "a name or source length"); b.append(n.s);
                putLen(b, n.s2.size(), "a name length"); b.append(n.s2);
                putLen(b, static_cast<uint64_t>(n.i), "a class's variable count");
                putLen(b, n.links.size() / 2, "a variable count");
                for (uint32_t id : n.links) putU32(b, id);
            } break;
            case serde::Tag::Module: {  // module import name
                putLen(b, n.s.size(), "a name or source length"); b.append(n.s);
            } break;
        }
    }
    putU32(b, rootId);
    return b;
}

inline std::pair<std::vector<serde::Node>, uint32_t> decode(const std::string& data) {
    Reader r(data);
    r.expect("KDMP", 4);
    const uint8_t version = r.u8();
    if (version != kVersion && version != kVersionWithoutNamesOrBytes)
        throw KiritoError("unsupported dump version " + std::to_string(version));
    const bool current = version == kVersion;
    uint32_t n = r.u32();
    // Each record is at least one tag byte, so a count exceeding the input is corrupt — reject before
    // allocating to avoid a huge/bad allocation.
    if (n > data.size()) throw KiritoError("corrupt dump: object count exceeds data size");
    // Grow incrementally rather than sizing to the untrusted `n`: a Node is ~80 B but the smallest
    // record is 1 B, so `vector(n)` with n≈data.size() is an ~80× zeroed-allocation amplification
    // (a modest hostile blob forces multi-GB). reserve() a modest floor; if the stream runs short the
    // Reader throws before the vector can grow past the real record count.
    std::vector<serde::Node> nodes;
    nodes.reserve(std::min<std::size_t>(n, std::size_t{1} << 16));
    for (uint32_t i = 0; i < n; ++i) {
        nodes.emplace_back();
        serde::Node& nd = nodes.back();
        uint8_t t = r.u8();
        switch (t) {
            case 0: { nd.tag = serde::Tag::None; } break;
            case 1: { nd.tag = serde::Tag::Bool; nd.b = r.u8() != 0; } break;
            case 2: { nd.tag = serde::Tag::Integer; nd.i = r.i64(); } break;
            case 3: { nd.tag = serde::Tag::Float; nd.f = r.f64(); } break;
            case 4: { nd.tag = serde::Tag::String; nd.s = r.bytes(r.u32()); } break;
            case 5: { nd.tag = serde::Tag::List; uint32_t c = r.u32(); for (uint32_t k = 0; k < c; ++k) nd.links.push_back(r.u32()); } break;
            case 6: { nd.tag = serde::Tag::Dict; uint32_t c = r.u32(); for (uint64_t k = 0; k < static_cast<uint64_t>(c) * 2; ++k) nd.links.push_back(r.u32()); } break;
            case 7: { nd.tag = serde::Tag::Set; uint32_t c = r.u32(); for (uint32_t k = 0; k < c; ++k) nd.links.push_back(r.u32()); } break;
            case 8: { nd.tag = serde::Tag::Object; nd.s = r.bytes(r.u32()); uint32_t c = r.u32(); for (uint64_t k = 0; k < static_cast<uint64_t>(c) * 2; ++k) nd.links.push_back(r.u32()); } break;
            case 9: { nd.tag = serde::Tag::Stateful; nd.s = r.bytes(r.u32()); nd.links.push_back(r.u32()); } break;
            case kNativeStatefulTag: {
                nd.tag = serde::Tag::Stateful; nd.native = true;
                nd.s = r.bytes(r.u32()); nd.links.push_back(r.u32());
            } break;
            case 10: { nd.tag = serde::Tag::Function; nd.s = r.bytes(r.u32()); if (current) nd.s2 = r.bytes(r.u32()); uint32_t c = r.u32(); for (uint64_t k = 0; k < static_cast<uint64_t>(c) * 2; ++k) nd.links.push_back(r.u32()); } break;
            case 11: { nd.tag = serde::Tag::Class; nd.s = r.bytes(r.u32()); nd.s2 = r.bytes(r.u32()); nd.i = r.u32(); uint32_t c = r.u32(); for (uint64_t k = 0; k < static_cast<uint64_t>(c) * 2; ++k) nd.links.push_back(r.u32()); } break;
            case 12: { nd.tag = serde::Tag::Module; nd.s = r.bytes(r.u32()); } break;
            case 14: {
                if (!current) throw KiritoError("bad dump tag");
                nd.tag = serde::Tag::Bytes; nd.s = r.bytes(r.u32());
            } break;
            default: { throw KiritoError("bad dump tag"); } break;
        }
    }
    uint32_t rootId = r.u32();
    if (!r.atEnd()) throw KiritoError("trailing data after dump root (corrupt or concatenated blob)");
    return {std::move(nodes), rootId};
}

inline std::string write(KiritoVM& vm, Handle root) {
    auto [nodes, rootId] = serde::flatten(vm, root, "dump");
    return encode(nodes, rootId);
}

inline Handle read(KiritoVM& vm, const std::string& data) {
    try {
        auto [nodes, rootId] = decode(data);
        return serde::rebuild(vm, nodes, rootId);
    } catch (const KiritoThrow&) {
        throw;  // a diagnostic, or a value thrown by _setstate_ (or a class body) while rebuilding: keep it
    } catch (const std::exception& e) {
        // Same contract as the text codec's loads: corrupt input yields a clean Kirito error, never a
        // raw C++ exception. Both codecs share one rebuild, so they must report its failures alike.
        throw KiritoError("corrupt dump data: " + std::string(e.what()));
    }
}

}  // namespace dumpfmt

class DumpModule : public NativeModule {
public:
    std::string name() const override { return "dump"; }
    void setup(ModuleBuilder& m) override {
        // dumps(value) -> Bytes: the compact binary blob (use io.open(path, "wb").write(...) or the
        // dump.save helper to persist it).
        m.fn("dumps", {{"value"}}, "Bytes", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return vm.alloc(std::make_unique<BytesVal>(dumpfmt::write(vm, Args(vm, a, "dumps")[0])));
        });
        // loads(data) -> value: data is the Bytes from dumps (a String of the same bytes is accepted too).
        m.fn("loads", {{"data"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Value v = Args(vm, a, "loads")[0];
            const Object& o = vm.arena().deref(v.handle());
            if (const auto* b = dynamic_cast<const BytesVal*>(&o)) return dumpfmt::read(vm, b->data);
            if (v.isString()) return dumpfmt::read(vm, v.asStringRef());
            throw KiritoError("loads expects a Bytes (or String) of dump data");
        });
        m.fn("save", {{"value"}, {"path", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // save(value, path): serialize `value` straight to a file (dumps + write in one step).
            Args args(vm, a, "save");
            const std::string blob = dumpfmt::write(vm, args[0]);   // first: a failure must not empty the file
            serde::saveBlob(args[1].asStringRef("save path"), blob);
            return vm.none();
        });
        m.fn("load", {{"path", "String"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return dumpfmt::read(vm, serde::loadBlob(Args(vm, a, "load")[0].asStringRef("load path")));
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
