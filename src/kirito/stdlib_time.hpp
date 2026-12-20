#ifndef KIRITO_STDLIB_TIME_HPP
#define KIRITO_STDLIB_TIME_HPP

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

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

// Portable UTC broken-down-time -> epoch seconds (POSIX timegm / Windows _mkgmtime aren't standard).
// Pure civil-date arithmetic (Howard Hinnant's days-from-civil algorithm) so it needs no globals or
// timezone state and matches gmtime_r round-trips.
inline int64_t timegmCompat(const std::tm& tm) {
    // A month outside 0..11 carries into the year, as in C mktime.
    const int64_t monthOfYear = (tm.tm_mon % 12 + 12) % 12;
    int64_t y = static_cast<int64_t>(tm.tm_year) + 1900 + (tm.tm_mon - monthOfYear) / 12;
    int64_t m = monthOfYear + 1;
    int64_t d = tm.tm_mday;
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    int64_t yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + doe - 719468;  // days since 1970-01-01
    // hour/min/sec widened to int64 before scaling — an int `tm_hour * 3600` would overflow `int`.
    return days * 86400 + static_cast<int64_t>(tm.tm_hour) * 3600
                        + static_cast<int64_t>(tm.tm_min) * 60 + tm.tm_sec;
}

// Inverse of timegmCompat: epoch seconds -> broken-down UTC fields, via the same pure civil arithmetic
// (Hinnant's civil-from-days). Unlike the platform gmtime_r/gmtime_s — whose valid range differs across
// platforms (Windows rejects negative time_t and years beyond ~3000) — this handles the full int64
// range identically everywhere, so DateTime behaves the same on Linux and Windows.
inline void gmtimeCompat(int64_t secs, std::tm& tm) {
    int64_t days = secs / 86400, rem = secs % 86400;
    if (rem < 0) { rem += 86400; --days; }                  // floor toward -inf: rem in [0, 86399]
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;                                          // [0, 146096]
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;     // [0, 399]
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);                   // [0, 365]
    int64_t mp = (5 * doy + 2) / 153;                                        // [0, 11]
    int64_t d = doy - (153 * mp + 2) / 5 + 1;                                // [1, 31]
    int64_t m = mp < 10 ? mp + 3 : mp - 9;                                   // [1, 12]
    y += (m <= 2);
    // Validate the TRUE (int64) year before narrowing to int. A pathological epoch yields a |year| far
    // beyond int range; `static_cast<int>(y - 1900)` would wrap and a later range check on the narrowed
    // tm_year could then wrongly ACCEPT a corrupt DateTime. DateTime's contract is year in [-9999, 9999].
    if (y < -9999 || y > 9999)
        throw KiritoError("DateTime: epoch " + std::to_string(secs) +
                          " is out of representable range (year " + std::to_string(y) + ")");
    tm = std::tm{};
    tm.tm_year = static_cast<int>(y - 1900);
    tm.tm_mon = static_cast<int>(m - 1);
    tm.tm_mday = static_cast<int>(d);
    tm.tm_hour = static_cast<int>(rem / 3600);
    tm.tm_min = static_cast<int>((rem % 3600) / 60);
    tm.tm_sec = static_cast<int>(rem % 60);
    int64_t wd = (days % 7 + 4) % 7;                         // 1970-01-01 was a Thursday (tm_wday 4)
    tm.tm_wday = static_cast<int>(wd < 0 ? wd + 7 : wd);     // 0=Sunday … 6=Saturday
    std::tm jan{};
    jan.tm_year = tm.tm_year; jan.tm_mon = 0; jan.tm_mday = 1;
    tm.tm_yday = static_cast<int>(days - timegmCompat(jan) / 86400);
}

// Days in a (1-based) month of a proleptic-Gregorian year, for field-range validation.
inline int daysInMonthUTC(int64_t year, int month) {
    static const int dim[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2) {
        bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        return leap ? 29 : 28;
    }
    return dim[month - 1];
}

// Formats a UTC time by the directives of glibc's strftime, with its flags, widths and modifiers, in the C
// locale. The C library's own strftime will not do: it takes the zone (%Z, %z) and the epoch (%s) from the
// local time zone, and which directives it knows depends on the platform.
class DateFormatter {
public:
    DateFormatter(const std::tm& tm, int64_t epoch)
        : tm_(tm), year_(static_cast<int64_t>(tm.tm_year) + 1900), epoch_(epoch) {}

    std::string format(std::string_view fmt) const {
        std::string out;
        for (std::size_t at = 0; at < fmt.size();) {
            const std::size_t percent = std::min(fmt.find('%', at), fmt.size());
            out += fmt.substr(at, percent - at);
            at = percent;
            if (at < fmt.size()) {
                const Directive d = parse(fmt.substr(at));
                out += expand(d);
                at += d.source.size();
            }
            if (out.size() > kMaxRepeat) throw KiritoError("format result too large");
        }
        return out;
    }

private:
    struct Directive {
        std::string_view source;             // all of it, from the '%' to the letter
        char pad = 0;                        // the last of the flags '_', '-' and '0'
        bool upper = false, swapCase = false;
        std::size_t width = 0;
        char modifier = 0;                   // 'E' or 'O'
        char letter = 0;                     // 0 if the format ends before it
    };
    struct Number { int64_t value; std::size_t digits; char fill; };

    static Directive parse(std::string_view s) {
        Directive d;
        std::size_t i = 1;
        auto more = [&] { return i < s.size(); };
        for (; more(); ++i) {
            if (s[i] == '_' || s[i] == '-' || s[i] == '0') d.pad = s[i];
            else if (s[i] == '^') d.upper = true;
            else if (s[i] == '#') d.swapCase = true;
            else break;
        }
        for (; more() && s[i] >= '0' && s[i] <= '9'; ++i) {
            d.width = d.width * 10 + static_cast<std::size_t>(s[i] - '0');
            if (d.width > kMaxRepeat) throw KiritoError("format width too large");
        }
        if (more() && (s[i] == 'E' || s[i] == 'O')) d.modifier = s[i++];
        if (more()) d.letter = s[i++];
        d.source = s.substr(0, i);
        return d;
    }

    static std::string padded(std::string_view text, std::size_t width, char fill) {
        return std::string(width > text.size() ? width - text.size() : 0, fill).append(text);
    }

    static std::string formatNumber(Number n, const Directive& d) {
        const std::string sign = n.value < 0 ? "-" : "";
        const std::string digits = std::to_string(n.value).substr(sign.size());
        if (d.pad == '-') return padded(sign + digits, d.width, ' ');
        const char fill = d.pad == '_' ? ' ' : d.pad == '0' ? '0' : n.fill;
        const std::size_t width = std::max(d.width, n.digits);
        if (fill == ' ') return padded(sign + digits, width, ' ');
        return sign + padded(digits, width - std::min(width, sign.size()), '0');
    }

    static bool takesModifier(char modifier, char letter) {
        const std::string_view refused = modifier == 'E' ? "aAbBdDeFgGhHIjklmMSUVwW" : modifier == 'O' ? "aAcDFxXY" : "";
        return refused.find(letter) == std::string_view::npos;
    }

    std::string expand(const Directive& d) const {
        const char fill = d.pad == '0' ? '0' : ' ';
        std::string out;
        if (!takesModifier(d.modifier, d.letter)) out = padded(d.source, d.width, fill);
        else if (d.letter == 'z') out = padded("+", d.width, fill) + formatNumber({0, 4, '0'}, d);
        else if (auto n = number(d.letter)) out = formatNumber(*n, d);
        else if (auto pattern = composed(d.letter); !pattern.empty()) out = padded(format(pattern), d.width, fill);
        else out = padded(word(d.letter).value_or(std::string(d.source)), d.width, fill);

        auto is = [&](std::string_view letters) { return letters.find(d.letter) != std::string_view::npos; };
        if (d.swapCase && is("pZ"))
            for (char& c : out) { if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a'); }
        else if ((d.upper && d.letter != 'P') || (d.swapCase && is("aAbBh")))
            for (char& c : out) { if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A'); }
        return out;
    }

    std::optional<Number> number(char letter) const {
        switch (letter) {
            case 'C': { return Number{(year_ - floorMod(year_, 100)) / 100, 1, '0'}; } break;
            case 'd': { return Number{tm_.tm_mday, 2, '0'}; } break;
            case 'e': { return Number{tm_.tm_mday, 2, ' '}; } break;
            case 'g': { return Number{floorMod(isoWeek().first, 100), 2, '0'}; } break;
            case 'G': { return Number{isoWeek().first, 1, '0'}; } break;
            case 'H': { return Number{tm_.tm_hour, 2, '0'}; } break;
            case 'I': { return Number{hour12(), 2, '0'}; } break;
            case 'j': { return Number{tm_.tm_yday + 1, 3, '0'}; } break;
            case 'k': { return Number{tm_.tm_hour, 2, ' '}; } break;
            case 'l': { return Number{hour12(), 2, ' '}; } break;
            case 'm': { return Number{tm_.tm_mon + 1, 2, '0'}; } break;
            case 'M': { return Number{tm_.tm_min, 2, '0'}; } break;
            case 's': { return Number{epoch_, 1, ' '}; } break;
            case 'S': { return Number{tm_.tm_sec, 2, '0'}; } break;
            case 'u': { return Number{daysSinceMonday() + 1, 1, '0'}; } break;
            case 'U': { return Number{(tm_.tm_yday + 7 - tm_.tm_wday) / 7, 2, '0'}; } break;
            case 'V': { return Number{isoWeek().second, 2, '0'}; } break;
            case 'w': { return Number{tm_.tm_wday, 1, '0'}; } break;
            case 'W': { return Number{(tm_.tm_yday + 7 - daysSinceMonday()) / 7, 2, '0'}; } break;
            case 'y': { return Number{floorMod(year_, 100), 2, '0'}; } break;
            case 'Y': { return Number{year_, 1, '0'}; } break;
            default: { return std::nullopt; } break;
        }
    }

    static std::string_view composed(char letter) {
        switch (letter) {
            case 'c': { return "%a %b %e %H:%M:%S %Y"; } break;
            case 'D': case 'x': { return "%m/%d/%y"; } break;
            case 'F': { return "%Y-%m-%d"; } break;
            case 'r': { return "%I:%M:%S %p"; } break;
            case 'R': { return "%H:%M"; } break;
            case 'T': case 'X': { return "%H:%M:%S"; } break;
            default: { return ""; } break;
        }
    }

    std::optional<std::string> word(char letter) const {
        static constexpr std::array<const char*, 7> days = {
            "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
        static constexpr std::array<const char*, 12> months = {
            "January", "February", "March", "April", "May", "June",
            "July", "August", "September", "October", "November", "December"};
        const std::string day = days[static_cast<std::size_t>(tm_.tm_wday)];
        const std::string month = months[static_cast<std::size_t>(tm_.tm_mon)];
        switch (letter) {
            case 'a': { return day.substr(0, 3); } break;
            case 'A': { return day; } break;
            case 'b': case 'h': { return month.substr(0, 3); } break;
            case 'B': { return month; } break;
            case 'p': { return tm_.tm_hour < 12 ? "AM" : "PM"; } break;
            case 'P': { return tm_.tm_hour < 12 ? "am" : "pm"; } break;
            case 'Z': { return "UTC"; } break;
            case 'n': { return "\n"; } break;
            case 't': { return "\t"; } break;
            case '%': { return "%"; } break;
            default: { return std::nullopt; } break;
        }
    }

    static int64_t floorMod(int64_t a, int64_t b) { return (a % b + b) % b; }
    int hour12() const { return (tm_.tm_hour + 11) % 12 + 1; }
    int daysSinceMonday() const { return (tm_.tm_wday + 6) % 7; }
    // The ISO 8601 year and week: a week belongs to the year its Thursday is in.
    std::pair<int64_t, int> isoWeek() const {
        auto daysInYear = [](int64_t year) { return 337 + daysInMonthUTC(year, 2); };
        const int thursday = tm_.tm_yday - daysSinceMonday() + 3;
        if (thursday < 0) return {year_ - 1, (thursday + daysInYear(year_ - 1)) / 7 + 1};
        if (thursday >= daysInYear(year_)) return {year_ + 1, 1};
        return {year_, thursday / 7 + 1};
    }

    const std::tm& tm_;
    int64_t year_;
    int64_t epoch_;
};

// Minimal strptime covering the common UTC fields (%Y %m %d %H %M %S and literal separators). Avoids
// the platform strptime (absent on Windows). Returns false if the text doesn't match the format —
// which includes out-of-range fields (month 99, day 32, hour 25) and any unconverted trailing input,
// so malformed text fails to parse instead of silently normalizing to a
// garbage-but-plausible date. (Construction via `time.make` deliberately keeps C-mktime rollover.)
inline bool strptimeCompat(std::string_view text, std::string_view fmt, std::tm& tm) {
    std::size_t at = 0;
    auto number = [&](std::size_t width, int& out) {
        const std::size_t start = at;
        int v = 0;
        for (; at < text.size() && at - start < width && text[at] >= '0' && text[at] <= '9'; ++at)
            v = v * 10 + (text[at] - '0');
        out = v;
        return at > start;
    };
    auto literal = [&](char c) { return at < text.size() && text[at++] == c; };
    int year = 1900, month = 1, day = 1;   // what a partial format leaves unset
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] != '%') {
            if (!literal(fmt[i])) return false;
            continue;
        }
        if (++i == fmt.size()) return false;
        switch (fmt[i]) {
            case 'Y': { if (!number(4, year)) return false; } break;
            case 'm': { if (!number(2, month)) return false; } break;
            case 'd': { if (!number(2, day)) return false; } break;
            case 'H': { if (!number(2, tm.tm_hour)) return false; } break;
            case 'M': { if (!number(2, tm.tm_min)) return false; } break;
            case 'S': { if (!number(2, tm.tm_sec)) return false; } break;
            case '%': { if (!literal('%')) return false; } break;
            default: { return false; } break;  // unsupported directive
        }
    }
    if (at != text.size()) return false;  // unconverted trailing input ("2024-01-01XYZ") -> no match
    if (day < 1 || day > daysInMonthUTC(year, month)) return false;   // a month outside 1..12 has 0 days
    if (tm.tm_hour > 23 || tm.tm_min > 59 || tm.tm_sec > 59) return false;
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    return true;
}

// A point in calendar time, broken into fields. Constructed from a Unix
// timestamp (seconds since the epoch, UTC). Exposes year/month/day/hour/minute/second plus
// formatting; immutable once built.
class DateTime : public NativeClass<DateTime> {
public:
    static constexpr const char* kTypeName = "DateTime";
    int64_t epoch = 0;  // whole seconds since 1970-01-01 UTC
    std::tm tm{};       // broken-down UTC fields
    bool initialized_ = false;  // true once a value is fully built; guards _setstate_ (see below)

    DateTime() { setEpoch(0); }                       // empty value for serialize/dump reconstruction
    explicit DateTime(int64_t secs) { setEpoch(secs); initialized_ = true; }

    // Set the epoch and recompute the broken-down UTC fields, keeping `epoch` and `tm` consistent.
    // Uses the portable gmtimeCompat (not the platform gmtime, whose range differs across OSes), so the
    // accepted epoch range is the same on every platform; reject epochs outside a sane year range
    // rather than emit a nonsense date.
    void setEpoch(int64_t secs) {
        epoch = secs;
        gmtimeCompat(secs, tm);
        int64_t year = static_cast<int64_t>(tm.tm_year) + 1900;
        if (year < -9999 || year > 9999)
            throw KiritoError("DateTime: epoch " + std::to_string(secs) + " is out of representable range");
    }

    std::string iso() const {
        int year = tm.tm_year + 1900;
        char buf[64];
        // A negative year needs the sign OUTSIDE the 4-digit zero pad ("-0005", not "%04d"'s "-005",
        // where the sign eats a pad digit) — matching the sign-aware convention of the format mini-spec.
        std::snprintf(buf, sizeof(buf), "%s%04d-%02d-%02dT%02d:%02d:%02d",
                      year < 0 ? "-" : "", year < 0 ? -year : year, tm.tm_mon + 1, tm.tm_mday,
                      tm.tm_hour, tm.tm_min, tm.tm_sec);
        return buf;
    }
    std::string str(StringifyCtx&) const override { return "DateTime(" + iso() + ")"; }

    // Value semantics: two DateTimes are equal when they denote the same instant (epoch). The epoch
    // is an exact int64, so equality and hash agree — a DateTime is hashable (usable as a Dict/Set
    // key).
    bool equals(const ObjectArena&, const Object& other) const override {
        const auto* d = dynamic_cast<const DateTime*>(&other);
        return d && d->epoch == epoch;
    }
    bool hashable() const override { return true; }
    HashValue hash() const override { return hashmix::hashInt(epoch); }

    std::vector<std::string> inspectMembers() const override {
        return {"year: Integer", "month: Integer", "day: Integer", "hour: Integer",
                "minute: Integer", "second: Integer", "weekday: Integer", "yearday: Integer",
                "timestamp: Integer", "add(seconds) -> DateTime", "sub(seconds) -> DateTime",
                "diff(other) -> Integer", "iso() -> String", "isoformat() -> String", "format(fmt) -> String"};
    }

    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        if (name == "year") return vm.makeInt(tm.tm_year + 1900);
        if (name == "month") return vm.makeInt(tm.tm_mon + 1);
        if (name == "day") return vm.makeInt(tm.tm_mday);
        if (name == "hour") return vm.makeInt(tm.tm_hour);
        if (name == "minute") return vm.makeInt(tm.tm_min);
        if (name == "second") return vm.makeInt(tm.tm_sec);
        if (name == "weekday") return vm.makeInt(tm.tm_wday);   // 0 = Sunday
        if (name == "yearday") return vm.makeInt(tm.tm_yday + 1);
        if (name == "timestamp") return vm.makeInt(epoch);   // an attribute, like the other UTC fields
        // Arithmetic: add/sub a number of seconds -> a new DateTime; diff -> seconds between two.
        if (name == "add" || name == "sub")
            return makeMethod(vm,
                std::string(name), {"seconds"},
                [self, sub = (name == "sub")](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                    if (a.size() != 1) throw KiritoError("add/sub expects 1 argument (seconds)");
                    const Object& o = vm.arena().deref(a[0]);
                    int64_t delta;
                    if (o.kind() == ValueKind::Integer) delta = static_cast<const IntVal&>(o).value();
                    else if (o.kind() == ValueKind::Float) delta = toInt64Checked(static_cast<const FloatVal&>(o).value(), "add/sub");  // NaN/inf/range-safe
                    else throw KiritoError("add/sub expects a number of seconds");
                    int64_t base = static_cast<DateTime&>(vm.arena().deref(self)).epoch;
                    // Overflow-safe (no UB even for delta == INT64_MIN); a wrapped epoch would be nonsense anyway.
                    int64_t result;
                    bool overflow = sub ? __builtin_sub_overflow(base, delta, &result)
                                        : __builtin_add_overflow(base, delta, &result);
                    if (overflow) throw KiritoError("DateTime arithmetic overflow");
                    return vm.alloc(std::make_unique<DateTime>(result));
                }, std::vector<Handle>{self});
        if (name == "diff")
            return makeMethod(vm,
                "diff", {"other"},
                [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                    if (a.size() != 1) throw KiritoError("diff expects 1 argument (a DateTime)");
                    const auto* other = dynamic_cast<const DateTime*>(&vm.arena().deref(a[0]));
                    if (!other) throw KiritoError("diff expects a DateTime");
                    return vm.makeInt(static_cast<DateTime&>(vm.arena().deref(self)).epoch - other->epoch);
                }, std::vector<Handle>{self});
        if (name == "iso" || name == "isoformat")
            return makeMethod(vm,
                "iso", {},
                [self](KiritoVM& vm, std::span<const Handle>) -> Handle {
                    return vm.makeString(static_cast<DateTime&>(vm.arena().deref(self)).iso());
                }, std::vector<Handle>{self});
        if (name == "format")
            return makeMethod(vm,
                "format", {"fmt"},
                [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                    Args(vm, a, "format").require(1);                       // guard the positional fast path (a[0] OOB otherwise)
                    auto& dt = static_cast<DateTime&>(vm.arena().deref(self));
                    const Object& o = vm.arena().deref(a[0]);
                    if (o.kind() != ValueKind::String) throw KiritoError("format expects a String");
                    return vm.makeString(DateFormatter(dt.tm, dt.epoch).format(static_cast<const StrVal&>(o).value()));
                }, std::vector<Handle>{self});
        // --- serialization (serialize / dump): a DateTime is fully determined by its epoch. ---
        if (name == "_getstate_")
            return makeMethod(vm, "_getstate_", {},
                [self](KiritoVM& vm, std::span<const Handle>) -> Handle {
                    return vm.makeInt(static_cast<DateTime&>(vm.arena().deref(self)).epoch);
                }, std::vector<Handle>{self});
        if (name == "_setstate_")
            return makeMethod(vm, "_setstate_", {"state"},
                [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                    Args(vm, a, "_setstate_").require(1);                  // guard the positional fast path (a[0] OOB otherwise)
                    auto& d = static_cast<DateTime&>(vm.arena().deref(self));
                    // DateTime is immutable + hashable (a Dict/Set key). _setstate_ exists ONLY for the
                    // deserializer's alloc(empty) -> _setstate_(epoch) path; re-homing an established value
                    // in place would corrupt any container keyed on it. So it is one-shot: refuse once built.
                    if (d.initialized_)
                        throw KiritoError("DateTime _setstate_: cannot re-initialize an established DateTime "
                                          "(it is immutable once built)");
                    const Object& o = vm.arena().deref(a[0]);
                    if (o.kind() != ValueKind::Integer)
                        throw KiritoError("DateTime _setstate_: expected an Integer epoch");
                    d.setEpoch(static_cast<const IntVal&>(o).value());
                    d.initialized_ = true;
                    return vm.none();
                }, std::vector<Handle>{self});
        return Object::getAttr(vm, self, name);
    }
};

// The `time` module: high-precision clocks and a small datetime facility.
class TimeModule : public NativeModule {
public:
    std::string name() const override { return "time"; }

    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();
        using namespace std::chrono;

        // Let serialize/dump reconstruct a DateTime: build an empty one; _setstate_ fills it in.
        vm.registerDeserializer("DateTime", [](KiritoVM& v, Handle) -> Handle {
            return v.alloc(std::make_unique<DateTime>());
        });

        // time() -> Float seconds since the Unix epoch (wall clock).
        m.fn("time", {}, "Float", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return Value(vm, duration<double>(system_clock::now().time_since_epoch()).count());
        });

        // timens() -> Integer nanoseconds since the epoch (wall clock).
        m.fn("timens", {}, "Integer", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return Value(vm, static_cast<int64_t>(duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count()));
        });

        // monotonic() -> Float seconds from a steady clock (for measuring intervals).
        m.fn("monotonic", {}, "Float", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return Value(vm, duration<double>(steady_clock::now().time_since_epoch()).count());
        });

        // perfcounterns() -> Integer nanoseconds from the highest-resolution steady clock.
        m.fn("perfcounterns", {}, "Integer", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            return Value(vm, static_cast<int64_t>(duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count()));
        });

        // sleep(seconds) — Float or Integer seconds.
        m.fn("sleep", {{"seconds", "Number"}}, "", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            double secs = Args(vm, a, "sleep")[0].asFloat("sleep");
            // Guard the one float entry point that reaches an int64 duration_cast: a non-finite or
            // absurd value would overflow it (UB — `sleep(inf)` returned immediately) or request a
            // multi-billion-year sleep (`sleep(1e18)` hung). Reject both, like the rest of the
            // numeric stack rejects out-of-range float->int conversions.
            if (!std::isfinite(secs)) throw KiritoError("sleep: seconds must be a finite number");
            if (secs > 1e9) throw KiritoError("sleep: seconds too large (maximum 1e9)");
            if (secs > 0) std::this_thread::sleep_for(duration<double>(secs));
            return Value::None(vm);
        });

        // datetime(timestamp) -> DateTime; with no arg (or None), the current UTC time.
        m.fn("datetime", {{"timestamp", "", vm.none()}}, "DateTime", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "datetime");
            int64_t secs;
            if (args.empty() || args[0].isNone())
                secs = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
            else if (args[0].isInt())
                secs = args[0].asInt("datetime timestamp");   // exact: an Integer epoch must not lose precision via double
            else {
                // Casting a non-finite or out-of-range double to int64 is UB (and GCC's -fsanitize=undefined
                // does not flag float-cast-overflow), so guard before the cast — like math.floor/ceil.
                double d = args[0].asFloat("datetime timestamp");
                if (std::isnan(d)) throw KiritoError("datetime: cannot convert NaN to a timestamp");
                if (std::isinf(d)) throw KiritoError("datetime: cannot convert infinity to a timestamp");
                if (!doubleFitsInt64(d)) throw KiritoError("datetime: timestamp out of representable range");
                secs = static_cast<int64_t>(d);
            }
            return vm.alloc(std::make_unique<DateTime>(secs));
        });

        // now() -> DateTime for the current UTC time (convenience).
        m.fn("now", {}, "DateTime", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            int64_t secs = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
            return vm.alloc(std::make_unique<DateTime>(secs));
        });

        // make(year, month, day[, hour, minute, second]) -> DateTime built from UTC components.
        m.fn("make", {{"year", "Integer"}, {"month", "Integer"}, {"day", "Integer"}, {"hour", "Integer", vm.makeInt(0)}, {"minute", "Integer", vm.makeInt(0)}, {"second", "Integer", vm.makeInt(0)}}, "DateTime", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "make");
            // Bound each component well within `int` (margin for the `-1900`/`-1` below and the int
            // tm fields) — else the component arithmetic is signed-overflow UB. A huge in-band value
            // still produces an out-of-epoch-range DateTime, which the constructor rejects cleanly.
            auto iv = [&](std::size_t i, int dflt) -> int {
                if (i >= args.size()) return dflt;
                int64_t v = args[i].asInt("make component");
                if (v < -2000000000 || v > 2000000000) throw KiritoError("make: date component out of range");
                return static_cast<int>(v);
            };
            std::tm tm{};
            tm.tm_year = iv(0, 1970) - 1900;
            tm.tm_mon = iv(1, 1) - 1;
            tm.tm_mday = iv(2, 1);
            tm.tm_hour = iv(3, 0);
            tm.tm_min = iv(4, 0);
            tm.tm_sec = iv(5, 0);
            return vm.alloc(std::make_unique<DateTime>(timegmCompat(tm)));
        });

        // strptime(text, format) -> DateTime, parsing UTC fields with the given strftime format.
        m.fn("strptime", {{"text", "String"}, {"format", "String"}}, "DateTime", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "strptime");
            std::tm tm{};
            if (!strptimeCompat(args[0].asStringRef("strptime text"),
                                args[1].asStringRef("strptime format"), tm))
                throw KiritoError("strptime: text does not match format");
            return vm.alloc(std::make_unique<DateTime>(timegmCompat(tm)));
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
