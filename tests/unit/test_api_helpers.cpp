// The free helpers and raw classes of the C++ embedding API (docs/pages/11-cpp-api.md, sections 4, 10, 11, 13
// and 18): KiritoError / KiritoThrow and their fields, formatTraceback, the numeric helpers (toSize,
// parseDouble, floatClose, hexDigitValue, toHexLower, kMaxRepeat, toInt64Checked, doubleFitsInt64,
// integerFromUnsigned), the UTF-8 helpers, the stringify helpers (floatToString, floatToRoundtrip, reprString,
// stringifyChild, stringifyGuarded), the key helpers, EqualsGuard, and the raw ListVal / DictVal / SetVal /
// StrVal / BytesVal / EnvValue / scalar classes. Why C++ and not a .ki golden: each is a C++ function or class
// an embedder calls directly; none has a Kirito name. Expected values come from the documented formulas, IEEE
// 754, the UTF-8 standard and Python's repr and slice conventions, plus a seeded round-trip property.

#include <cmath>
#include <cstdint>
#include <algorithm>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

void exceptionTypes() {
    // KiritoError: what() is the message up to a NUL, message() the whole of it; no value; depth -1.
    KiritoError plain("bad thing");
    CHECK(std::string(plain.what()) == "bad thing" && plain.message() == "bad thing");
    CHECK(plain.value == Handle{} && plain.span.line == 0 && plain.file.empty() && plain.traceback.empty());
    CHECK(plain.depth == -1);
    KiritoError withNul(std::string("before\0after", 12), SourceSpan{3, 4, 5});
    CHECK(std::string(withNul.what()) == "before" && withNul.message().size() == 12);
    CHECK(withNul.span.line == 3 && withNul.span.col == 4 && withNul.span.length == 5);
    // KiritoThrow: a value and a fixed label.
    KiritoThrow t(Handle{5, 6}, SourceSpan{1, 2, 0});
    CHECK(t.value == (Handle{5, 6}) && t.span.line == 1 && std::string(t.what()) == "Kirito value thrown" && t.depth == -1);
    // KiritoError is-a KiritoThrow is-a std::exception: each catch arm sees it.
    bool asThrow = false, asStd = false;
    try { throw KiritoError("x"); } catch (const KiritoThrow& e) { asThrow = e.value == Handle{}; }
    try { throw KiritoThrow(Handle{1, 1}); } catch (const std::exception& e) { asStd = std::string(e.what()) == "Kirito value thrown"; }
    CHECK(asThrow && asStd);
    // unhashableError: the one spelling.
    CHECK(unhashableError("List").message() == "unhashable type 'List'");

    KiritoVM vm;
    // A NUL inside a native's error message reaches a Kirito catch whole.
    vm.registerGlobal("failNul", vm.alloc(std::make_unique<NativeFunction>(
        "failNul", [](KiritoVM&, std::span<const Handle>) -> Handle { throw KiritoError(std::string("a\0b", 3)); })));
    CHECK(vm.stringify(vm.runSource("var n = 0\ntry:\n    failNul()\ncatch String as e:\n    n = len(e)\nn\n")) == "3");
    // A Kirito throw records its call depth; a C++ error keeps -1.
    try {
        Value(vm, vm.runSource("Function(): throw 1\n")).call({});
        CHECK(false);
    } catch (const KiritoError&) {
        CHECK(false);
    } catch (const KiritoThrow& e) {
        CHECK(e.depth >= 0 && e.span.line == 1 && Value(vm, e.value).asInt() == 1);
    }
    try {
        Value(vm, 1) / Value(vm, 0);
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(e.depth == -1 && e.message() == "division by zero");
    }
}

void tracebackFormatting() {
    CHECK(formatTraceback({}).empty());
    std::vector<TraceFrame> tb{{"inner", "lib.ki", 7}, {"", "", 3}, {"<module>", "app.ki", 12}};
    CHECK(formatTraceback(tb) ==
          "Traceback (most recent call last):\n"
          "  File \"app.ki\", line 12, in <module>\n"
          "  File \"<main>\", line 3, in <function>\n"
          "  File \"lib.ki\", line 7, in inner\n");
    // The traceback of a real error, rendered.
    KiritoVM vm;
    try {
        vm.runSource("var a = Function(): return 1 // 0\nvar b = Function(): return a()\nb()\n", "t.ki");
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(formatTraceback(e.traceback) ==
              "Traceback (most recent call last):\n"
              "  File \"t.ki\", line 3, in <module>\n"
              "  File \"t.ki\", line 2, in b\n"
              "  File \"t.ki\", line 1, in a\n");
    }
    // An anonymous function's frame.
    try {
        vm.runSource("var call = Function(g): return g(1)\ncall(Function(x): return x // 0)\n", "anon.ki");
        CHECK(false);
    } catch (const KiritoError& e) {
        CHECK(!e.traceback.empty() && e.traceback[0].function == "<function>" && e.traceback[0].file == "anon.ki");
    }
}

void numericHelpers() {
    // toSize: exact where size_t is wide enough, saturating where it is not.
    CHECK(toSize(0) == 0 && toSize(int64_t{123}) == 123 && toSize(uint8_t{255}) == 255);
    const std::size_t big = toSize(std::uint64_t{1} << 40);
    if constexpr (sizeof(std::size_t) == 8) CHECK(big == static_cast<std::size_t>(std::uint64_t{1} << 40));
    else CHECK(big == std::numeric_limits<std::size_t>::max());
    CHECK(toSize(std::numeric_limits<std::uint64_t>::max()) == std::numeric_limits<std::size_t>::max());
    // parseDouble: underflow and overflow are values; only a non-number throws.
    std::size_t used = 0;
    CHECK(parseDouble("1.5") == 1.5 && parseDouble("-0") == 0.0 && std::signbit(parseDouble("-0")));
    CHECK(parseDouble("5e-324") == std::numeric_limits<double>::denorm_min());
    CHECK(parseDouble("1e-400") == 0.0);
    CHECK(parseDouble("1e400") == std::numeric_limits<double>::infinity());
    CHECK(parseDouble("-1e400") == -std::numeric_limits<double>::infinity());
    CHECK(std::isnan(parseDouble("nan")) && parseDouble("inf") == std::numeric_limits<double>::infinity());
    CHECK(parseDouble("2.5xyz", &used) == 2.5 && used == 3);
    CHECK(parseDouble("  7", &used) == 7.0 && used == 3);
    CHECK(parseDouble("0x10") == 16.0);
    CHECK_THROWS_MSG(parseDouble("abc"), "parseDouble: no conversion");
    CHECK_THROWS_MSG(parseDouble(""), "parseDouble: no conversion");
    CHECK_THROWS_MSG(parseDouble("nan(1)"), "parseDouble: nan(...) is not a number");
    bool invalidArgument = false;
    try { parseDouble("x"); } catch (const std::invalid_argument&) { invalidArgument = true; }
    CHECK(invalidArgument);
    // floatClose: |a - b| <= max(relTol * max(|a|, |b|), absTol); NaN never close; equal infinities are.
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(floatClose(1.0, 1.0 + 1e-10, 1e-9, 0.0) && !floatClose(1.0, 1.0 + 1e-8, 1e-9, 0.0));
    CHECK(floatClose(0.0, 1e-300, 1e-9, 1e-299) && !floatClose(0.0, 1e-300, 1e-9, 0.0));
    CHECK(floatClose(inf, inf, 0.0, 0.0) && !floatClose(inf, -inf, 1.0, 1.0) && !floatClose(inf, 1e308, 1.0, 1e308));
    CHECK(!floatClose(nan, nan, 1.0, 1.0) && !floatClose(nan, 0.0, 1.0, 1.0));
    CHECK(floatClose(-0.0, 0.0, 0.0, 0.0) && floatClose(100.0, 101.0, 0.01, 0.0) && !floatClose(100.0, 102.0, 0.01, 0.0));
    // hexDigitValue / toHexLower.
    const std::string hexDigits = "0123456789abcdefABCDEF";
    const int hexValues[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 10, 11, 12, 13, 14, 15};
    bool allHex = true;
    for (std::size_t k = 0; k < hexDigits.size(); ++k) allHex = allHex && hexDigitValue(hexDigits[k]) == hexValues[k];
    CHECK(allHex);
    CHECK(hexDigitValue('g') == -1 && hexDigitValue('G') == -1 && hexDigitValue(' ') == -1 && hexDigitValue('\0') == -1);
    CHECK(hexDigitValue(static_cast<char>(0xFF)) == -1 && hexDigitValue('/') == -1 && hexDigitValue(':') == -1);
    CHECK(toHexLower(std::string()).empty() && toHexLower(std::string("\x00\xff\x10\xab", 4)) == "00ff10ab");
    const unsigned char raw[] = {0xde, 0xad, 0xbe, 0xef};
    CHECK(toHexLower(raw, 4) == "deadbeef" && toHexLower(raw, 0).empty());
    // kMaxRepeat: 256 Mi.
    CHECK(kMaxRepeat == 268435456ull);
    // toInt64Checked / doubleFitsInt64: the int64 boundary is [-2**63, 2**63).
    CHECK(toInt64Checked(1.9, "f") == 1 && toInt64Checked(-1.9, "f") == -1 && toInt64Checked(-0.0, "f") == 0);
    CHECK(toInt64Checked(-9223372036854775808.0, "f") == std::numeric_limits<int64_t>::min());
    CHECK(toInt64Checked(9223372036854774784.0, "f") == 9223372036854774784LL);   // the largest double below 2**63
    CHECK_THROWS_MSG(toInt64Checked(9223372036854775808.0, "floor"), "floor: result 9.22337203685478e+18 is out of Integer range");
    CHECK_THROWS_MSG(toInt64Checked(-9223372036854777856.0, "floor"), "floor: result -9.22337203685478e+18 is out of Integer range");
    CHECK_THROWS_MSG(toInt64Checked(nan, "round"), "round: cannot convert NaN to Integer");
    CHECK_THROWS_MSG(toInt64Checked(-inf, "round"), "round: cannot convert infinity to Integer");
    CHECK(doubleFitsInt64(-9223372036854775808.0) && !doubleFitsInt64(9223372036854775808.0));
    CHECK(doubleFitsInt64(std::nextafter(9223372036854775808.0, 0.0)) && !doubleFitsInt64(nan) && !doubleFitsInt64(inf));
    // integerFromUnsigned.
    CHECK(integerFromUnsigned(0) == 0 && integerFromUnsigned(9223372036854775807ull) == std::numeric_limits<int64_t>::max());
    CHECK_THROWS_MSG(integerFromUnsigned(9223372036854775808ull),
                     "integer overflow: 9223372036854775808 is out of the Integer range (use int.BigInt for exact, bits for wrapping arithmetic)");
}

void utf8Helpers() {
    // Starts and lengths, invalid bytes counted one each, without reading past the end.
    const std::string mixed = "a\xc3\xa9\xe6\x97\xa5\xf0\x9f\x98\x80";   // a, é, 日, 😀
    CHECK(utf8Length(mixed) == 4 && (utf8Starts(mixed) == std::vector<std::size_t>{0, 1, 3, 6}));
    CHECK(utf8Length("") == 0 && utf8Starts("").empty() && utf8Length("naïve") == 5);
    CHECK(utf8Length("\xff\xfe") == 2 && utf8Length("\x80") == 1);
    CHECK(utf8Length("\xe6\x97") == 1);                                  // truncated: one start, no overrun
    CHECK(utf8DecodeAt(mixed, 0) == 'a' && utf8DecodeAt(mixed, 1) == 0xE9);
    CHECK(utf8DecodeAt(mixed, 3) == 0x65E5 && utf8DecodeAt(mixed, 6) == 0x1F600);
    CHECK(utf8DecodeAt("\xe6\x97", 0) == 0xE6 && utf8DecodeAt("\xf0\x9f", 0) == 0xF0 && utf8DecodeAt("\xc3", 0) == 0xC3);
    // Encode and decode round-trip at every length boundary.
    const unsigned cps[] = {0x0, 0x41, 0x7F, 0x80, 0xE9, 0x7FF, 0x800, 0x65E5, 0xFFFF, 0x10000, 0x1F600, 0x10FFFF};
    const std::size_t widths[] = {1, 1, 1, 2, 2, 2, 3, 3, 3, 4, 4, 4};
    bool roundTrip = true;
    for (std::size_t k = 0; k < std::size(cps); ++k) {
        std::string out = "x";
        utf8Encode(cps[k], out);
        roundTrip = roundTrip && out.size() == 1 + widths[k] && utf8DecodeAt(out, 1) == cps[k] && utf8Length(out) == 2;
    }
    CHECK(roundTrip);
    std::string e;
    utf8Encode(0x1F600, e);
    CHECK(e == "\xf0\x9f\x98\x80");
    // The bytes at each edge of the surrogate gap and the top of the code space (Unicode, table 3-7).
    const auto enc = [](unsigned cp) { std::string o; utf8Encode(cp, o); return o; };
    CHECK(enc(0xD7FF) == "\xed\x9f\xbf" && enc(0xE000) == "\xee\x80\x80" && enc(0x10FFFF) == "\xf4\x8f\xbf\xbf");
    // No UTF-8 form: a surrogate, or anything above U+10FFFF. It throws and leaves `out` as it was.
    CHECK_THROWS_MSG(enc(0xD800), "utf8Encode: U+D800 is not a Unicode scalar value (above U+10FFFF or a surrogate)");
    CHECK_THROWS_MSG(enc(0xDBFF), "utf8Encode: U+DBFF is not a Unicode scalar value");
    CHECK_THROWS_MSG(enc(0xDC00), "utf8Encode: U+DC00 is not a Unicode scalar value");
    CHECK_THROWS_MSG(enc(0xDFFF), "utf8Encode: U+DFFF is not a Unicode scalar value");
    CHECK_THROWS_MSG(enc(0x110000), "utf8Encode: U+110000 is not a Unicode scalar value");
    CHECK_THROWS_MSG(enc(0x7FFFFFFF), "utf8Encode: U+7FFFFFFF is not a Unicode scalar value");
    CHECK_THROWS_MSG(enc(0xFFFFFFFF), "utf8Encode: U+FFFFFFFF is not a Unicode scalar value");
    std::string kept = "keep";
    try {
        utf8Encode(0xD800, kept);
    } catch (const KiritoError&) {
    }
    CHECK(kept == "keep");
    // Exhaustive over the code space and past it: every scalar value encodes to the shortest valid UTF-8 (judged
    // by firstInvalidUtf8, a separate validator) and decodes back; every other value throws.
    bool scalarsOk = true, othersThrow = true;
    for (unsigned cp = 0; cp <= 0x110100; ++cp) {
        const bool scalar = cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF);
        std::string o;
        try {
            utf8Encode(cp, o);
            const std::size_t width = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
            scalarsOk = scalarsOk && scalar && o.size() == width && !firstInvalidUtf8(o) && utf8DecodeAt(o, 0) == cp;
        } catch (const KiritoError&) {
            othersThrow = othersThrow && !scalar && o.empty();
        }
    }
    CHECK(scalarsOk && othersThrow);
    // Case mapping: ASCII, Latin-1, Latin Extended-A; anything else unchanged.
    CHECK(utf8ToUpperCp('a') == 'A' && utf8ToUpperCp('Z') == 'Z' && utf8ToUpperCp('1') == '1');
    CHECK(utf8ToUpperCp(0xE9) == 0xC9 && utf8ToUpperCp(0xFF) == 0x178 && utf8ToUpperCp(0xF7) == 0xF7 && utf8ToUpperCp(0xDF) == 0xDF);
    CHECK(utf8ToUpperCp(0x105) == 0x104 && utf8ToUpperCp(0x142) == 0x141 && utf8ToUpperCp(0x17C) == 0x17B);
    CHECK(utf8ToUpperCp(0x131) == 'I' && utf8ToUpperCp(0x17F) == 'S' && utf8ToUpperCp(0x3B1) == 0x3B1);
    CHECK(utf8ToLowerCp('A') == 'a' && utf8ToLowerCp(0xC9) == 0xE9 && utf8ToLowerCp(0xD7) == 0xD7 && utf8ToLowerCp(0x178) == 0xFF);
    CHECK(utf8ToLowerCp(0x104) == 0x105 && utf8ToLowerCp(0x141) == 0x142 && utf8ToLowerCp(0x17B) == 0x17C);
    CHECK(utf8ToLowerCp(0x130) == 'i' && utf8ToLowerCp(0x391) == 0x391);
    // Upper then lower returns every lowercase letter of the covered ranges.
    bool caseRoundTrip = true;
    for (unsigned cp = 0x100; cp <= 0x17E; ++cp)
        if (utf8ToLowerCp(cp) == cp && utf8ToUpperCp(cp) != cp && cp != 0x131 && cp != 0x17F)
            caseRoundTrip = caseRoundTrip && utf8ToLowerCp(utf8ToUpperCp(cp)) == cp;
    CHECK(caseRoundTrip);
}

void stringifyHelpers() {
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(floatToString(2.0) == "2.0" && floatToString(0.1) == "0.1" && floatToString(-0.0) == "-0.0");
    CHECK(floatToString(0.1 + 0.2) == "0.3" && floatToString(1e20) == "1e+20" && floatToString(1.5e-7) == "1.5e-07");
    CHECK(floatToString(std::numeric_limits<double>::quiet_NaN()) == "nan" && floatToString(-inf) == "-inf");
    CHECK(floatToString(-std::numeric_limits<double>::quiet_NaN()) == "nan");
    CHECK(floatToString(std::numeric_limits<double>::max()) == "1.7976931348623157e+308");
    CHECK(floatToString(123456789012345678.0) == "1.23456789012346e+17");
    CHECK(floatToRoundtrip(0.1) == "0.1" && floatToRoundtrip(0.1 + 0.2) == "0.30000000000000004");
    CHECK(floatToRoundtrip(100000.0) == "100000.0" && floatToRoundtrip(1e16) == "1e+16" && floatToRoundtrip(2.0) == "2.0");
    CHECK(floatToRoundtrip(5e-324) == "5e-324" && floatToRoundtrip(inf) == "inf");
    CHECK(floatToRoundtrip(std::numeric_limits<double>::max()) == "1.7976931348623157e+308");
    // Property: floatToRoundtrip parses back to the same double, for random bit patterns (seeded).
    std::mt19937_64 rng(20261221);
    int mismatches = 0, finite = 0;
    for (int k = 0; k < 20000; ++k) {
        const uint64_t bits = rng();
        double d;
        std::memcpy(&d, &bits, sizeof d);
        if (!std::isfinite(d)) continue;
        ++finite;
        const double back = parseDouble(floatToRoundtrip(d));
        if (std::memcmp(&back, &d, sizeof d) != 0) ++mismatches;
    }
    CHECK(mismatches == 0 && finite > 19000);
    // reprString: Python's quoting choice and escapes.
    CHECK(reprString("a") == "'a'" && reprString("") == "''");
    CHECK(reprString("it's") == "\"it's\"" && reprString("say \"hi\"") == "'say \"hi\"'");
    CHECK(reprString("both ' and \"") == "'both \\' and \"'");
    CHECK(reprString("a\nb\tc\rd\\e") == "'a\\nb\\tc\\rd\\\\e'");
    CHECK(reprString(std::string("\x00\x01\x7f", 3)) == "'\\x00\\x01\\x7f'");
    CHECK(reprString("é日") == "'é日'");
}

// A container type of our own, printed with stringifyGuarded + stringifyChild.
struct Box : NativeClass<Box> {
    static constexpr const char* kTypeName = "Box";
    Handle value;
    explicit Box(Handle v) : value(v) {}
    void children(std::vector<Handle>& out) const override { out.push_back(value); }
    std::string str(StringifyCtx& ctx) const override {
        return stringifyGuarded(this, ctx, "Box(", ")", [&] { return stringifyChild(ctx, value); });
    }
};

void containerPrinting() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle s = rs.add(vm.alloc(std::make_unique<Box>(vm.makeString("it's"))));
    CHECK(vm.stringify(s) == "Box(\"it's\")");                            // a String child is quoted
    Handle n = rs.add(vm.alloc(std::make_unique<Box>(vm.makeInt(3))));
    CHECK(vm.stringify(n) == "Box(3)");
    // A cycle through a List prints ... for the repeated object.
    Handle list = rs.add(vm.runSource("[]\n"));
    Handle cyc = rs.add(vm.alloc(std::make_unique<Box>(list)));
    static_cast<ListVal&>(vm.arena().deref(list)).append(vm.arena(), cyc);
    CHECK(vm.stringify(cyc) == "Box([Box(...)])");
    // Nesting past 1000 levels throws instead of exhausting the stack.
    Handle deep = vm.makeInt(0);
    for (int k = 0; k < 1100; ++k) deep = rs.add(vm.alloc(std::make_unique<Box>(deep)));
    CHECK_THROWS_MSG(vm.stringify(deep), "structure too deeply nested to stringify");
    // EqualsGuard: a counter that throws past kMaxDepth.
    CHECK(EqualsGuard::kMaxDepth == 1000);
    {
        std::vector<std::unique_ptr<EqualsGuard>> guards;
        for (int k = 0; k < EqualsGuard::kMaxDepth; ++k) guards.push_back(std::make_unique<EqualsGuard>());
        CHECK_THROWS_MSG(EqualsGuard(), "maximum comparison recursion depth exceeded (cyclic structure?)");
    }
    EqualsGuard again;                                                    // the depth was released
    (void)again;
}

void keyHelpers() {
    KiritoVM vm;
    RootScope rs(vm);
    const ObjectArena& arena = vm.arena();
    Handle list = rs.add(vm.runSource("[1]\n"));
    Handle nan = rs.add(vm.makeFloat(std::numeric_limits<double>::quiet_NaN()));
    requireHashable(arena.deref(vm.makeInt(1)));
    CHECK_THROWS_MSG(requireHashable(arena.deref(list)), "unhashable type 'List'");
    requireUsableKey(arena, arena.deref(rs.add(vm.makeFloat(1.5))));
    CHECK_THROWS_MSG(requireUsableKey(arena, arena.deref(nan)), "NaN cannot be used as a Dict or Set key");
    CHECK_THROWS_MSG(requireUsableKey(arena, arena.deref(list)), "unhashable type 'List'");
    Handle a = rs.add(vm.makeString("k")), b = rs.add(vm.makeString("k"));
    CHECK(keysEqual(arena, a, b) && keysEqual(arena, a, a));
    CHECK(keysEqual(arena, vm.makeInt(1), rs.add(vm.makeFloat(1.0))) && !keysEqual(arena, a, vm.makeInt(1)));
    CHECK(keysEqual(arena, nan, nan) && !keysEqual(arena, nan, rs.add(vm.makeFloat(std::numeric_limits<double>::quiet_NaN()))));
}

void rawContainers() {
    KiritoVM vm;
    RootScope rs(vm);
    // ListVal.
    Handle lh = rs.add(vm.runSource("[]\n"));
    auto& l = static_cast<ListVal&>(vm.arena().deref(lh));
    l.append(vm.arena(), vm.makeInt(1));
    l.append(vm.arena(), vm.makeInt(3));
    l.insertElem(vm.arena(), 1, vm.makeInt(2));
    l.insertElem(vm.arena(), 0, vm.makeInt(0));
    l.insertElem(vm.arena(), 4, vm.makeInt(4));
    l.setElem(vm.arena(), 2, vm.makeInt(20));
    CHECK(vm.stringify(lh) == "[0, 1, 20, 3, 4]" && l.elems.size() == 5);
    l.clearElems();
    CHECK(l.elems.empty() && vm.stringify(lh) == "[]");
    // DictVal.
    Handle dh = rs.add(vm.runSource("{}\n"));
    auto& d = static_cast<DictVal&>(vm.arena().deref(dh));
    Handle k1 = rs.add(vm.makeString("one")), k2 = rs.add(vm.makeString("two"));
    d.set(vm.arena(), k1, vm.makeInt(1));
    d.set(vm.arena(), k2, vm.makeInt(2));
    d.set(vm.arena(), rs.add(vm.makeString("one")), vm.makeInt(11));   // an equal key overwrites in place
    CHECK(d.count == 2 && vm.stringify(dh) == "{'one': 11, 'two': 2}");
    const Handle* found = d.find(vm.arena(), k2);
    CHECK(found && *found == vm.makeInt(2) && d.find(vm.arena(), vm.makeInt(9)) == nullptr);
    CHECK(d.keys().size() == 2 && d.keys()[0] == k1 && d.pairs()[1].second == vm.makeInt(2));
    std::optional<Handle> taken = d.take(vm.arena(), k1);
    CHECK(taken && *taken == vm.makeInt(11) && d.count == 1 && !d.take(vm.arena(), k1));
    CHECK(!d.remove(vm.arena(), k1) && d.remove(vm.arena(), k2) && d.count == 0);
    CHECK_THROWS_MSG(d.popArbitrary(), "popitem: dictionary is empty");
    d.set(vm.arena(), vm.makeInt(1), vm.makeInt(10));
    d.set(vm.arena(), vm.makeInt(2), vm.makeInt(20));
    std::pair<Handle, Handle> last = d.popArbitrary();
    CHECK(last.first == vm.makeInt(2) && last.second == vm.makeInt(20) && d.count == 1);
    CHECK_THROWS_MSG(d.set(vm.arena(), rs.add(vm.runSource("[]\n")), vm.none()), "unhashable type 'List'");
    CHECK_THROWS_MSG(d.find(vm.arena(), rs.add(vm.runSource("[]\n"))), "unhashable type 'List'");
    CHECK_THROWS_MSG(d.take(vm.arena(), rs.add(vm.runSource("[]\n"))), "unhashable type 'List'");
    d.clear();
    CHECK(d.count == 0 && d.keys().empty());
    // SetVal.
    Handle sh = rs.add(vm.runSource("Set()\n"));
    auto& st = static_cast<SetVal&>(vm.arena().deref(sh));
    CHECK(st.add(vm.arena(), vm.makeInt(1)) && !st.add(vm.arena(), vm.makeInt(1)) && st.add(vm.arena(), vm.makeInt(2)));
    CHECK(st.count == 2 && st.contains(vm.arena(), vm.makeInt(1)) && !st.contains(vm.arena(), vm.makeInt(3)));
    CHECK(st.remove(vm.arena(), vm.makeInt(1)) && !st.remove(vm.arena(), vm.makeInt(1)));
    CHECK(st.items().size() == 1 && st.popArbitrary() == vm.makeInt(2) && st.count == 0);
    CHECK_THROWS_MSG(st.popArbitrary(), "pop from an empty Set");
    CHECK_THROWS_MSG(st.add(vm.arena(), rs.add(vm.makeFloat(std::numeric_limits<double>::quiet_NaN()))),
                     "NaN cannot be used as a Dict or Set key");
    st.add(vm.arena(), vm.makeInt(5));
    st.clear();
    CHECK(st.count == 0 && st.items().empty());
}

void rawScalarsAndSequences() {
    KiritoVM vm;
    CHECK(IntVal(-5).value() == -5 && FloatVal(2.5).value() == 2.5 && BoolVal(true).value());
    CHECK(IntVal(7).kind() == ValueKind::Integer && FloatVal(1.0).typeName() == "Float" && !BoolVal(false).truthy());
    StrVal ascii("hello"), wide("hé日");
    CHECK(ascii.isAscii() && !wide.isAscii() && ascii.value() == "hello");
    CHECK((wide.codePointStarts() == std::vector<std::size_t>{0, 1, 3}));
    CHECK(&wide.codePointStarts() == &wide.codePointStarts());          // cached
    BytesVal bytes(std::string("\x00\xff", 2));
    CHECK(bytes.data.size() == 2 && bytes.isBytesValue() && bytes.typeName() == "Bytes");
    RootScope rs(vm);
    Handle bh = rs.add(vm.alloc(std::make_unique<BytesVal>(std::string("raw"))));
    CHECK(Value(vm, bh).isBytes() && Bytes(vm, bh).data() == "raw");
    CHECK(Value(vm, vm.ellipsis()).typeName() == "Ellipsis");
}

void environments() {
    KiritoVM vm;
    RootScope rs(vm);
    Handle outer = rs.add(vm.newScope(vm.global()));
    Handle inner = rs.add(vm.newScope(outer));
    auto& o = static_cast<EnvValue&>(vm.arena().deref(outer));
    auto& i = static_cast<EnvValue&>(vm.arena().deref(inner));
    o.define(vm.arena(), "x", vm.makeInt(1));
    o.define(vm.arena(), "y", vm.makeInt(2));
    o.define(vm.arena(), "x", vm.makeInt(10));                         // define overwrites
    CHECK(o.size() == 2 && o.findLocal("x") && *o.findLocal("x") == vm.makeInt(10) && !o.findLocal("z"));
    CHECK(o.assignLocal(vm.arena(), "y", vm.makeInt(20)) && !o.assignLocal(vm.arena(), "z", vm.makeInt(1)));
    CHECK(!o.findLocal("z") && *o.findLocal("y") == vm.makeInt(20));
    std::string names;
    for (const auto& [name, h] : o.locals()) { (void)h; names += name + ","; }
    CHECK(names == "x,y,");
    CHECK(i.hasParent() && i.parent() == outer && !i.findLocal("x"));
    std::optional<Handle> viaChain = envLookup(vm.arena(), inner, "x");
    CHECK(viaChain && *viaChain == vm.makeInt(10));
    CHECK(envLookup(vm.arena(), inner, "len").has_value());              // reaches the global scope
    CHECK(!envLookup(vm.arena(), inner, "nope_nothing").has_value());
    i.define(vm.arena(), "x", vm.makeInt(99));                         // shadows the parent's
    CHECK(*envLookup(vm.arena(), inner, "x") == vm.makeInt(99));
    // define carries the write barrier: a young value in an old scope survives a minor collection.
    vm.collectGarbage();
    o.define(vm.arena(), "young", vm.makeString("young value"));
    vm.minorCollect();
    CHECK(vm.stringify(*o.findLocal("young")) == "young value");
}


// The CERT INT32-C overflow conditions: an oracle written without the compiler builtins checkedAdd & co. use.
bool addOverflows(int64_t a, int64_t b) {
    constexpr int64_t kMax = std::numeric_limits<int64_t>::max(), kMin = std::numeric_limits<int64_t>::min();
    return (b > 0 && a > kMax - b) || (b < 0 && a < kMin - b);
}
bool subOverflows(int64_t a, int64_t b) {
    constexpr int64_t kMax = std::numeric_limits<int64_t>::max(), kMin = std::numeric_limits<int64_t>::min();
    return (b < 0 && a > kMax + b) || (b > 0 && a < kMin + b);
}
bool mulOverflows(int64_t a, int64_t b) {
    constexpr int64_t kMax = std::numeric_limits<int64_t>::max(), kMin = std::numeric_limits<int64_t>::min();
    if (a > 0) return b > 0 ? a > kMax / b : b < kMin / a;
    if (a < 0) return b > 0 ? a < kMin / b : (b != 0 && a < kMax / b);
    return false;
}
// The message of the KiritoError `fn` throws, or "" when it throws none.
std::string throwsText(auto fn) {
    try {
        fn();
    } catch (const KiritoError& e) {
        return e.message();
    }
    return "";
}
std::string overflowText(const std::string& expression) {
    return "integer overflow: " + expression +
           " is out of the Integer range (use int.BigInt for exact, bits for wrapping arithmetic)";
}

// checkedAdd / checkedSub / checkedMul / checkedNeg / checkedAbs / checkedFloorDiv / floorMod / checkedPow /
// checkedShl (common.hpp, section 18): exact, or the documented overflow error naming the expression. Seeded random
// operands biased to the edges of the range, against the CERT conditions and Python's floor semantics.
void checkedIntegerHelpers() {
    constexpr int64_t kMax = std::numeric_limits<int64_t>::max(), kMin = std::numeric_limits<int64_t>::min();
    std::mt19937_64 rng(20261222);
    const std::vector<int64_t> edges{0, 1, -1, 2, -2, 3, 7, -7, 3037000499, 3037000500, -3037000500, 4294967296,
                                     kMax, kMin, kMax - 1, kMin + 1, kMax / 2, kMin / 2, 1000000007};
    auto pick = [&]() -> int64_t {
        switch (rng() % 3) {
            case 0: return edges[static_cast<std::size_t>(rng() % edges.size())];   // < size(): exact on 32-bit too
            case 1: return static_cast<int64_t>(rng());
            default: return static_cast<int64_t>(rng() % 2000001) - 1000000;
        }
    };
    for (int i = 0; i < 20000; ++i) {
        const int64_t a = pick(), b = pick();
        const std::string sa = std::to_string(a), sb = std::to_string(b);
        if (addOverflows(a, b)) CHECK(throwsText([&] { checkedAdd(a, b); }) == overflowText(sa + " + " + sb));
        else CHECK(checkedAdd(a, b) == static_cast<int64_t>(static_cast<uint64_t>(a) + static_cast<uint64_t>(b)));
        if (subOverflows(a, b)) CHECK(throwsText([&] { checkedSub(a, b); }) == overflowText(sa + " - " + sb));
        else CHECK(checkedSub(a, b) == static_cast<int64_t>(static_cast<uint64_t>(a) - static_cast<uint64_t>(b)));
        if (mulOverflows(a, b)) CHECK(throwsText([&] { checkedMul(a, b); }) == overflowText(sa + " * " + sb));
        else CHECK(checkedMul(a, b) == static_cast<int64_t>(static_cast<uint64_t>(a) * static_cast<uint64_t>(b)));
        if (b == 0) continue;
        if (a == kMin && b == -1) {
            CHECK(throwsText([&] { checkedFloorDiv(a, b); }) == overflowText(sa + " // " + sb));
            CHECK(floorMod(a, b) == 0);
            continue;
        }
        // Python: a == b * (a // b) + a % b (b * q itself may leave the range, so modulo 2**64), with a % b of b's
        // sign and smaller in magnitude; q is the largest integer not above a / b.
        const int64_t q = checkedFloorDiv(a, b), r = floorMod(a, b);
        CHECK(static_cast<int64_t>(static_cast<uint64_t>(b) * static_cast<uint64_t>(q) + static_cast<uint64_t>(r)) == a);
        if (q < kMax && !mulOverflows(b, q) && !mulOverflows(b, q + 1))   // the definition of the floor
            CHECK(b > 0 ? (b * q <= a && a < b * (q + 1)) : (b * q >= a && a > b * (q + 1)));
        CHECK(r == 0 || ((r < 0) == (b < 0)));
        CHECK(b > 0 ? (r >= 0 && r < b) : (r <= 0 && r > b));
    }
    CHECK(floorMod(kMin, -1) == 0 && floorMod(7, -1) == 0 && floorMod(-7, 2) == 1 && floorMod(7, -2) == -1);
    CHECK(checkedFloorDiv(-7, 2) == -4 && checkedFloorDiv(7, -2) == -4 && checkedFloorDiv(kMin, 1) == kMin);
    CHECK(checkedNeg(kMax) == -kMax && checkedNeg(0) == 0 && checkedAbs(kMin + 1) == kMax && checkedAbs(-3) == 3);
    CHECK(throwsText([] { checkedNeg(std::numeric_limits<int64_t>::min()); }) ==
          overflowText("-(-9223372036854775808)"));
    CHECK(throwsText([] { checkedAbs(std::numeric_limits<int64_t>::min()); }) ==
          overflowText("abs(-9223372036854775808)"));
    // checkedPow: repeated checked multiplication is the oracle; a negative base is written in parentheses.
    for (int64_t base : std::vector<int64_t>{0, 1, -1, 2, -2, 3, -3, 10, 3037000499, -3037000500, 2147483648}) {
        for (int64_t e = 0; e < 70; ++e) {
            int64_t want = 1;
            bool over = false;
            for (int64_t k = 0; k < e && !over; ++k) {
                if (mulOverflows(want, base)) over = true;
                else want *= base;
            }
            const std::string text = (base < 0 ? "(" + std::to_string(base) + ")" : std::to_string(base)) + " ** " +
                                     std::to_string(e);
            if (over) CHECK(throwsText([&] { checkedPow(base, e); }) == overflowText(text));
            else CHECK(checkedPow(base, e) == want);
        }
    }
    CHECK(checkedPow(-2, 63) == kMin && checkedPow(1, kMax) == 1 && checkedPow(-1, kMax) == -1 && checkedPow(0, 0) == 1);
    CHECK(checkedPow(0, kMax) == 0 && checkedPow(-1, kMax - 1) == 1);
    // checkedShl: a * 2**n exactly; shifting 0 never overflows, a shift of 64 or more always does otherwise.
    for (int64_t a : std::vector<int64_t>{1, -1, 3, -3, int64_t{1} << 40, -(int64_t{1} << 40), kMax, kMin}) {
        for (int64_t n = 0; n < 70; ++n) {
            bool over = n >= 64;
            int64_t want = a;
            for (int64_t k = 0; k < n && !over; ++k) {
                if (mulOverflows(want, 2)) over = true;
                else want *= 2;
            }
            if (over) CHECK(throwsText([&] { checkedShl(a, n); }) ==
                            overflowText("shl(" + std::to_string(a) + ", " + std::to_string(n) + ")"));
            else CHECK(checkedShl(a, n) == want);
        }
    }
    CHECK(checkedShl(0, 1000) == 0 && checkedShl(-1, 63) == kMin);
}

// The UTF-8 checks a native applies to text from outside (common.hpp, section 11): requireUtf8 / outsideText name
// the source and the absolute offset of the first bad byte (or the offset in the text read, without a start),
// utf8Width sizes a character from its lead byte, and readUtf8Chars completes a character its reads split.
void outsideTextChecks() {
    requireUtf8("plain ascii", "a file", 0);
    requireUtf8("caf\xc3\xa9 \xf0\x9f\x98\x80", "a file", std::nullopt);
    CHECK(throwsText([] { requireUtf8("ab\xff", "the file 'x.txt'", 100); }) ==
          "'utf-8' codec can't decode the file 'x.txt' at byte 102: invalid UTF-8 byte sequence");
    CHECK(throwsText([] { requireUtf8("abc\xc3", "standard input", std::nullopt); }) ==
          "'utf-8' codec can't decode standard input at byte 3 of the text read: invalid UTF-8 byte sequence");
    for (const char* bad : {"\x80", "\xc0\xaf", "\xe0\x80\xaf", "\xed\xa0\x80", "\xf4\x90\x80\x80", "\xf8\x88\x80\x80\x80"})
        CHECK(throwsText([&] { requireUtf8(bad, "s", 0); }) == "'utf-8' codec can't decode s at byte 0: invalid UTF-8 byte sequence");
    CHECK(outsideText("ok \xc3\xa9", "env", 0) == "ok \xc3\xa9");
    CHECK(throwsText([] { outsideText(std::string("a\0\xfe", 3), "env", 5); }) ==
          "'utf-8' codec can't decode env at byte 7: invalid UTF-8 byte sequence");
    CHECK(utf8Width(0x00) == 1 && utf8Width(0x7f) == 1 && utf8Width(0x80) == 1 && utf8Width(0xbf) == 1);
    CHECK(utf8Width(0xc3) == 2 && utf8Width(0xe2) == 3 && utf8Width(0xf0) == 4 && utf8Width(0xf8) == 1 && utf8Width(0xff) == 1);
    // A reader that hands out at most `chunk` bytes a call splits every multibyte character somewhere.
    const std::string text = "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80z\xc3\xa9";   // a é € 😀 z é: 6 characters
    for (std::size_t chunk = 1; chunk <= 5; ++chunk) {
        for (std::size_t chars = 0; chars <= 8; ++chars) {
            std::size_t at = 0, reads = 0;
            auto readRaw = [&](std::size_t k) {
                ++reads;
                const std::string out = text.substr(at, std::min({k, chunk, text.size() - at}));
                at += out.size();
                return out;
            };
            // A short read means the end to readUtf8Chars, so a source that splits reads must still fill each ask.
            auto filling = [&](std::size_t k) {
                std::string out;
                while (out.size() < k && at < text.size()) out += readRaw(k - out.size());
                return out;
            };
            const std::string got = readUtf8Chars(chars, filling);
            const std::size_t want = std::min<std::size_t>(chars, 6);
            std::size_t n = 0, bytes = 0;
            while (n < want) { bytes += utf8Width(static_cast<unsigned char>(text[bytes])); ++n; }
            CHECK(got == text.substr(0, bytes));
            CHECK(at == bytes || chars > 6);                      // never reads past the last character asked for
        }
    }
    // Bytes that are not UTF-8 end the read after the round that met them; the caller's check reports them.
    std::size_t pos = 0, calls = 0;
    const std::string broken = std::string("ab\xff\xfe") + std::string(40, 'c');
    const std::string upToBad = readUtf8Chars(20, [&](std::size_t k) {
        ++calls;
        const std::string out = broken.substr(pos, k);
        pos += out.size();
        return out;
    });
    CHECK(calls == 1 && upToBad == broken.substr(0, 20) && firstInvalidUtf8(upToBad) == std::optional<std::size_t>(2));
    CHECK(readUtf8Chars(0, [](std::size_t) -> std::string { throw std::logic_error("no read for 0 characters"); }).empty());
}

// The message builders natives use to fail in the interpreter's own words (section 18).
void errorMessageBuilders() {
    CHECK(calleeLabel("f") == "f()" && calleeLabel("") == "function");
    CHECK(missingArgumentError("f", "x").message() == "f() missing required argument 'x'");
    CHECK(unexpectedKeywordError("", "k").message() == "function got an unexpected keyword argument 'k'");
    CHECK(repeatedArgumentError("g", "p").message() == "g() got multiple values for argument 'p'");
    CHECK(tooManyPositionalError("h", 2, 5).message() == "h() takes at most 2 positional argument(s) but 5 given");
    CHECK(tooManyPositionalError("h", 0, 1, " (x)").message() == "h() takes at most 0 positional argument(s) but 1 given (x)");
    CHECK(tooFewPositionalError("h", 3, 0).message() == "h() takes at least 3 positional argument(s) but 0 given");
    CHECK(unsupportedBinaryError("A", BinOp::FloorDiv, "B").message() ==
          "type 'A' does not support the binary operator '//' with 'B'");
    CHECK(unsupportedBinaryError("A", BinOp::NotIn, "B").message() ==
          "type 'A' does not support the binary operator 'not in' with 'B'");
    CHECK(unsupportedUnaryError("A", UnOp::Neg).message() == "type 'A' does not support the unary operator '-'");
    CHECK(unsupportedUnaryError("A", UnOp::Not).message() == "type 'A' does not support the unary operator 'not'");
    CHECK(notIterableError("sum() argument is not iterable", "Integer").message() ==
          "sum() argument is not iterable, got 'Integer'");
    CHECK(unhashableError("List").message() == "unhashable type 'List'" && unhashableError("List").value == Handle{});
    // binOpMethod / unOpMethod: the special-method name, "" for the membership operators and `not`.
    CHECK(std::string(binOpMethod(BinOp::Pow)) == "_pow_" && std::string(binOpMethod(BinOp::In)).empty());
    CHECK(std::string(unOpMethod(UnOp::Neg)) == "_neg_");
}

// base64Encode (bytes.hpp): the RFC 4648 section 10 test vectors, the URL-safe alphabet and the unpadded form.
void base64Encoder() {
    const std::pair<const char*, const char*> vectors[] = {{"", ""}, {"f", "Zg=="}, {"fo", "Zm8="}, {"foo", "Zm9v"},
                                                           {"foob", "Zm9vYg=="}, {"fooba", "Zm9vYmE="},
                                                           {"foobar", "Zm9vYmFy"}};
    for (const auto& [in, out] : vectors) {
        CHECK(base64Encode(in) == out);
        std::string unpadded = out;
        while (!unpadded.empty() && unpadded.back() == '=') unpadded.pop_back();
        CHECK(base64Encode(in, false, false) == unpadded);
    }
    CHECK(base64Encode("\xfb\xff\xbf") == "+/+/" && base64Encode("\xfb\xff\xbf", true) == "-_-_");
    CHECK(base64Encode(std::string("\0\0\0\0", 4)) == "AAAAAA==");
    // Long input: every 3 bytes give 4 characters, whatever lies before them.
    std::string all;
    for (int i = 0; i < 256 * 3; ++i) all += static_cast<char>(i % 256);
    const std::string enc = base64Encode(all);
    CHECK(enc.size() == 1024 && enc.find('=') == std::string::npos && enc.substr(0, 4) == "AAEC");
}

}  // namespace

int main() {
    exceptionTypes();
    tracebackFormatting();
    numericHelpers();
    utf8Helpers();
    stringifyHelpers();
    containerPrinting();
    keyHelpers();
    rawContainers();
    rawScalarsAndSequences();
    environments();
    checkedIntegerHelpers();
    outsideTextChecks();
    errorMessageBuilders();
    base64Encoder();
    return RUN_TESTS();
}
