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
    CHECK_THROWS_MSG(toInt64Checked(9223372036854775808.0, "floor"), "floor: result out of Integer range");
    CHECK_THROWS_MSG(toInt64Checked(-9223372036854777856.0, "floor"), "floor: result out of Integer range");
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
    return RUN_TESTS();
}
