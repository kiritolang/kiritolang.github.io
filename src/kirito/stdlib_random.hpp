#ifndef KIRITO_STDLIB_RANDOM_HPP
#define KIRITO_STDLIB_RANDOM_HPP

#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include "builtins.hpp"
#include "bytes.hpp"        // Bytes wrapper + base64Encode (randomurlsafe)
#include "collections.hpp"
#include "fum/xoshiro256.hpp"
#include "hashing.hpp"      // toHex (randomhex)
#include "native.hpp"
#include "wide_int.hpp"
#include "rand_compat.hpp"  // OS CSPRNG (randombytes/randombelow)

namespace kirito {

// The bounds of a randint or randrange that hold no Integer, named with their values: "randint: empty range, a 5 is
// greater than b 3".
inline std::string emptyRandomRange(std::string_view who, std::string_view bounds) {
    return std::string(who) + ": empty range, " + std::string(bounds);
}

// Fill a fresh std::string with `n` bytes from the OS CSPRNG (or throw). Shared by randombytes/hex/
// urlsafe. `n` is validated non-negative and bounded by the module-wide repetition cap.
inline std::string secureRandomBytes(int64_t n, const char* who) {
    if (n < 0) throw KiritoError(std::string(who) + ": count must be non-negative");
    if (static_cast<uint64_t>(n) > kMaxRepeat) throw KiritoError(std::string(who) + ": count too large");
    std::string out(static_cast<std::size_t>(n), '\0');
    if (!randcompat::fillRandom(out.data(), out.size()))
        throw KiritoError(std::string(who) + ": OS secure random source unavailable");
    return out;
}

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

// A random generator object. There is no global RNG: you create a Random (default seed from the
// system, or an explicit seed for reproducibility) and call methods on it. Two engines are
// supported behind one uniform surface, chosen at construction time via `generator="xoshiro"` /
// `generator="mersennetwister"`:
//
//   * "xoshiro"          — fum::xoshiro256++ (Blackman-Vigna, 2019). 256-bit state, period 2^256-1,
//                          ~1.5-1.75x faster than Mersenne Twister on raw operator() and every
//                          <random> distribution. The DEFAULT.
//   * "mersennetwister" — std::mt19937_64. 19937-bit state, period 2^19937-1. Slower, longer
//                          period; kept for anyone who wants the historical `std` engine.
//
// Both satisfy `UniformRandomBitGenerator`, so every std::*_distribution accepts either engine
// verbatim — the class dispatches through a std::variant with std::visit.
class RandomState : public NativeClass<RandomState> {
public:
    static constexpr const char* kTypeName = "Random";

    // Engine variant: index 0 = xoshiro (the default), index 1 = Mersenne Twister. The order is
    // deliberate — a default-constructed Engine picks the DEFAULT engine.
    using Engine = std::variant<fum::xoshiro256, std::mt19937_64>;
    Engine engine;

    // Default constructor — used by the deserializer factory before `_setstate_` replaces the
    // engine anyway; picks the default (xoshiro) with a system-random seed.
    RandomState() : engine(fum::xoshiro256(systemSeed())) {}
    RandomState(uint64_t seed, bool useXoshiro)
        : engine(useXoshiro ? Engine(fum::xoshiro256(seed))
                            : Engine(std::mt19937_64(seed))) {}

    // The label reported by `.generator` and used as the serialization prefix.
    const char* generatorName() const {
        return engine.index() == 0 ? "xoshiro" : "mersennetwister";
    }

    static uint64_t systemSeed() {
        std::random_device rd;
        return (static_cast<uint64_t>(rd()) << 32) ^ rd();
    }

    // Parse a `generator=` kwarg into a boolean (true = xoshiro). Accepts the canonical spellings
    // "xoshiro" / "mersennetwister" plus the underlying-engine names "xoshiro256" / "mt19937",
    // so callers who know the specific engine can name it. Anything else throws.
    static bool parseGenerator(const std::string& name) {
        if (name == "xoshiro" || name == "xoshiro256") return true;
        if (name == "mersennetwister" || name == "mt19937") return false;
        throw KiritoError("Random: unknown generator '" + name +
                          "' (expected 'xoshiro' or 'mersennetwister')");
    }

    // `who` names the method and parameter in the error, e.g. "uniform a expected a number, got 'String'".
    static int64_t asInt(KiritoVM& vm, Handle h, const char* who) { return Value(vm, h).asInt(who); }
    static double asNum(KiritoVM& vm, Handle h, const char* who) { return Value(vm, h).asFloat(who); }
    // A number argument that may be absent OR hole-filled with None (makeMethod fills a skipped leading
    // optional slot with None when a LATER argument is passed by keyword — e.g. gauss(sigma = 2)). A
    // None slot means "use the default", not a type error.
    static double optNum(KiritoVM& vm, std::span<const Handle> a, std::size_t i, double dflt, const char* who) {
        if (i >= a.size() || vm.arena().deref(a[i]).kind() == ValueKind::None) return dflt;
        return asNum(vm, a[i], who);
    }

    // A uniform integer in [0, n), n > 0. Lemire's method, which is what libstdc++ does on 64-bit targets;
    // written out so that a seed gives the same integers on every platform and standard library.
    uint64_t below(uint64_t n) {
        return std::visit([n](auto& e) {
            wide::U128 product = wide::mulWide(e(), n);
            if (product.lo < n)
                for (const uint64_t unfair = (0 - n) % n; product.lo < unfair;) product = wide::mulWide(e(), n);
            return product.hi;
        }, engine);
    }
    // A uniform integer in [lo, hi]. The full 64-bit range has no representable size, but needs none.
    int64_t between(int64_t lo, int64_t hi) {
        const uint64_t span = static_cast<uint64_t>(hi) - static_cast<uint64_t>(lo);
        const uint64_t offset = span == UINT64_MAX ? std::visit([](auto& e) -> uint64_t { return e(); }, engine)
                                                   : below(span + 1);
        return static_cast<int64_t>(static_cast<uint64_t>(lo) + offset);
    }
    // The point u (in [0, 1)) of the way from a to b. Never b itself, although the rounded sum may reach it.
    static double between(double a, double b, double u) {
        const double distance = b - a;
        double x = std::isfinite(distance) ? distance * u + a : 2.0 * ((b / 2.0 - a / 2.0) * u + a / 2.0);
        return x == b && a != b ? std::nextafter(b, a) : x;
    }
    std::size_t indexBelow(std::size_t n) { return static_cast<std::size_t>(below(n)); }

    // Draw one element uniformly from `pool` WITH replacement — the shared primitive behind `choice`
    // (the k = 1 case, unwrapped to the element) and `choices` (k draws collected into a List).
    static Handle pickOne(RandomState& st, const std::vector<Handle>& pool) {
        return pool[st.indexBelow(pool.size())];
    }

    std::vector<std::string> inspectMembers() const override {
        return {
            "generator: String",
            "random() -> Float", "uniform(a, b) -> Float", "randint(a, b) -> Integer",
            "randrange(start, stop, step) -> Integer", "choice(seq)", "choices(population, k = 1) -> List",
            "shuffle(seq) -> None",
            "sample(population, k) -> List", "seed(a) -> None", "gauss(mu = 0.0, sigma = 1.0) -> Float",
            "normalvariate(mu = 0.0, sigma = 1.0) -> Float", "expovariate(lambd = 1.0) -> Float",
        };
    }

    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override {
        auto bind = [&](const char* nm, std::vector<std::string> params, NativeFn fn) {
            return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self});
        };
        auto rng = [](KiritoVM& vm, Handle self) -> RandomState& {
            return static_cast<RandomState&>(vm.arena().deref(self));
        };
        // Non-method attribute: which engine is active. Read-only from Kirito (assignment would
        // hit the base setAttr which rejects it, matching the other native modules).
        if (name == "generator")
            return vm.makeString(rng(vm, self).generatorName());
        if (name == "seed")
            return bind("seed", {"a"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {  // param name matches inspect "seed(a)"
                if (a.empty()) throw KiritoError("seed expects a value");
                uint64_t s = static_cast<uint64_t>(asInt(vm, a[0], "seed a"));
                // Re-seed the CURRENT engine (do not switch kind).
                std::visit([s](auto& e) { e.seed(s); }, rng(vm, self).engine);
                return vm.none();
            });
        if (name == "random")
            return bind("random", {}, [self, rng](KiritoVM& vm, std::span<const Handle>) -> Handle {
                double x = std::visit(
                    [](auto& e) { return std::uniform_real_distribution<double>(0.0, 1.0)(e); },
                    rng(vm, self).engine);
                return vm.makeFloat(x);
            });
        if (name == "uniform")
            return bind("uniform", {"a", "b"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.size() < 2) throw KiritoError("uniform expects (a, b)");
                double lo = asNum(vm, a[0], "uniform a"), hi = asNum(vm, a[1], "uniform b");
                if (!std::isfinite(lo) || !std::isfinite(hi))
                    throw KiritoError("uniform: a and b must be finite numbers");
                const double u = std::visit(
                    [](auto& e) { return std::uniform_real_distribution<double>(0.0, 1.0)(e); },
                    rng(vm, self).engine);
                return vm.makeFloat(RandomState::between(lo, hi, u));
            });
        if (name == "gauss" || name == "normalvariate")
            return bind(std::string(name).c_str(), {"mu", "sigma"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                double mu = optNum(vm, a, 0, 0.0, "gauss mu");      // mu default 0; a None slot (keyword sigma) is "absent"
                double sigma = optNum(vm, a, 1, 1.0, "gauss sigma");
                // Reject non-finite params too: a NaN slips past `sigma < 0` (NaN compares false),
                // so `gauss(0, nan)` silently returned a quiet NaN instead of a clear error.
                if (!std::isfinite(mu) || !std::isfinite(sigma))
                    throw KiritoError("gauss: mu and sigma must be finite numbers");
                if (sigma < 0.0) throw KiritoError("gauss: sigma must be non-negative");
                const double z = std::visit(   // scaled here: sigma 0 is outside std::normal_distribution's domain
                    [](auto& e) { return std::normal_distribution<double>(0.0, 1.0)(e); },
                    rng(vm, self).engine);
                return vm.makeFloat(z * sigma + mu);
            });
        if (name == "expovariate")
            return bind("expovariate", {"lambd"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                double lambda = optNum(vm, a, 0, 1.0, "expovariate lambd");
                if (!std::isfinite(lambda) || lambda <= 0.0)
                    throw KiritoError("expovariate: lambda must be positive and finite");
                double x = std::visit(
                    [lambda](auto& e) { return std::exponential_distribution<double>(lambda)(e); },
                    rng(vm, self).engine);
                return vm.makeFloat(x);
            });
        if (name == "randint")  // inclusive [a, b]
            return bind("randint", {"a", "b"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.size() < 2) throw KiritoError("randint expects (a, b)");
                int64_t lo = asInt(vm, a[0], "randint a"), hi = asInt(vm, a[1], "randint b");
                if (lo > hi)
                    throw KiritoError(
                        emptyRandomRange("randint", "a " + std::to_string(lo) + " is greater than b " + std::to_string(hi)));
                int64_t v = rng(vm, self).between(lo, hi);
                return vm.makeInt(v);
            });
        if (name == "randrange")  // randrange(stop) | randrange(start, stop[, step]) — like range
            return bind("randrange", {"start", "stop", "step"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                auto optInt = [&](Handle h, int64_t dflt, const char* who) -> int64_t {
                    return vm.arena().deref(h).kind() == ValueKind::None ? dflt : asInt(vm, h, who);
                };
                // makeMethod refuses a fourth argument. Not minArgs = 1: `randrange(stop = 5)` leaves `start` out.
                if (a.empty()) throw missingArgumentError("randrange", "stop");   // the wording of range()
                int64_t start = 0, stop = 0, step = 1;
                if (a.size() == 1) stop = asInt(vm, a[0], "randrange stop");                       // randrange(stop)
                else { start = optInt(a[0], 0, "randrange start"); stop = asInt(vm, a[1], "randrange stop"); }
                if (a.size() == 3) step = optInt(a[2], 1, "randrange step");
                if (step == 0) throw KiritoError("randrange: step must not be zero");
                // Count the members of range(start, stop, step), overflow-safe: stop-start can exceed
                // int64 for a wide span (signed subtraction would be UB), so work in unsigned wraparound.
                bool empty = step > 0 ? !(stop > start) : !(start > stop);
                if (empty)
                    throw KiritoError(emptyRandomRange("randrange", "start " + std::to_string(start) + ", stop " + std::to_string(stop) +
                                                                   ", step " + std::to_string(step)));
                uint64_t span = step > 0 ? static_cast<uint64_t>(stop) - static_cast<uint64_t>(start)
                                         : static_cast<uint64_t>(start) - static_cast<uint64_t>(stop);
                uint64_t ustep = step > 0 ? static_cast<uint64_t>(step) : (0ull - static_cast<uint64_t>(step));
                uint64_t count = span / ustep + (span % ustep != 0 ? 1 : 0);   // rounded up; span + ustep could wrap
                if (count > static_cast<uint64_t>(INT64_MAX)) throw KiritoError("randrange: range too large to sample");
                const uint64_t k = rng(vm, self).below(count);
                // start + k*step, overflow-safe; the result is in range by construction so it fits int64
                return vm.makeInt(static_cast<int64_t>(static_cast<uint64_t>(start) + k * static_cast<uint64_t>(step)));
            });
        if (name == "choice")   // one random element (scalar) — the k = 1 case of choices, unwrapped
            return bind("choice", {"seq"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.empty()) throw KiritoError("choice expects a sequence");
                auto items = vm.arena().deref(a[0]).iterate(vm);
                if (!items) throw notIterableError("choice expects an iterable", vm.arena().deref(a[0]).typeName());
                if (items.value().empty()) throw KiritoError("choice from empty sequence");
                return pickOne(rng(vm, self), items.value());
            });
        if (name == "choices")  // k random elements WITH replacement -> new List (Python random.choices)
            return bind("choices", {"population", "k"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.empty()) throw KiritoError("choices expects a population");
                auto items = vm.arena().deref(a[0]).iterate(vm);
                if (!items) throw notIterableError("choices expects an iterable population", vm.arena().deref(a[0]).typeName());
                const std::vector<Handle>& pool = items.value();
                if (pool.empty()) throw KiritoError("choices from empty population");
                // k defaults to 1 (like choice, but as a 1-element List); an explicit None is also 1.
                int64_t k = (a.size() < 2 || vm.arena().deref(a[1]).kind() == ValueKind::None) ? 1 : asInt(vm, a[1], "choices k");
                if (k < 0) throw KiritoError("choices: k must be non-negative");
                // Resource guard on the result length, the shared kMaxRepeat (common.hpp) used for
                // String/List/Bytes repetition — already used at the top of this file too.
                if (static_cast<uint64_t>(k) > kMaxRepeat)
                    throw KiritoError("choices: k too large");
                RootScope rs(vm);
                for (Handle h : pool) rs.add(h);   // keep the (possibly freshly-iterated) pool alive
                auto out = std::make_unique<ListVal>();
                out->elems.reserve(static_cast<std::size_t>(k));
                for (int64_t i = 0; i < k; ++i)
                    out->elems.push_back(rs.add(pickOne(rng(vm, self), pool)));
                return vm.alloc(std::move(out));
            });
        if (name == "shuffle")  // in place, requires a List
            return bind("shuffle", {"seq"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.empty()) throw KiritoError("shuffle requires a List");
                Object& o = vm.arena().deref(a[0]);
                if (o.kind() != ValueKind::List) throw KiritoError("shuffle requires a List");
                auto& e = static_cast<ListVal&>(o).elems;
                for (std::size_t i = e.size(); i > 1; --i) {
                    const std::size_t j = rng(vm, self).indexBelow(i);
                    std::swap(e[i - 1], e[j]);
                }
                return vm.none();
            });
        if (name == "sample")  // k unique elements -> new List
            return bind("sample", {"population", "k"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                if (a.size() < 2) throw KiritoError("sample expects (population, k)");
                auto items = vm.arena().deref(a[0]).iterate(vm);
                if (!items) throw notIterableError("sample expects an iterable population", vm.arena().deref(a[0]).typeName());
                std::vector<Handle> pool = items.value();
                int64_t k = asInt(vm, a[1], "sample k");
                if (k < 0 || toSize(k) > pool.size())
                    throw KiritoError("sample: k " + std::to_string(k) + " is out of range for a population of " +
                                      std::to_string(pool.size()));
                RootScope rs(vm);
                auto out = std::make_unique<ListVal>();
                for (std::size_t picked = 0; picked < toSize(k); ++picked) {
                    const std::size_t j = picked + rng(vm, self).indexBelow(pool.size() - picked);
                    std::swap(pool[picked], pool[j]);
                    out->elems.push_back(rs.add(pool[picked]));
                }
                return vm.alloc(std::move(out));
            });
        // --- serialization (serialize / dump): the full engine state, tagged with the generator
        // kind, so a restored generator continues the exact same stream on the same engine
        // (reproducible checkpoints). The standard/xoshiro engine's stream operators emit/parse
        // its complete internal state. Format: "<kind>:<engine-stream>" (e.g. "xoshiro:...",
        // "mersennetwister:..."). ---
        if (name == "_getstate_")
            return bind("_getstate_", {}, [self, rng](KiritoVM& vm, std::span<const Handle>) -> Handle {
                RandomState& st = rng(vm, self);
                std::ostringstream os;
                os << st.generatorName() << ':';
                std::visit([&os](auto& e) { os << e; }, st.engine);
                return vm.makeString(os.str());
            });
        if (name == "_setstate_")
            return bind("_setstate_", {"state"}, [self, rng](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                requireArgs(a, 1, "_setstate_");
                const Object& o = vm.arena().deref(a[0]);
                if (o.kind() != ValueKind::String)
                    throw KiritoError("Random _setstate_: expected the engine-state String");
                const std::string& s = static_cast<const StrVal&>(o).value();
                auto colon = s.find(':');
                if (colon == std::string::npos)
                    throw KiritoError("Random _setstate_: malformed engine state (missing kind prefix)");
                std::string kind = s.substr(0, colon);
                std::istringstream is(s.substr(colon + 1));
                RandomState& st = rng(vm, self);
                if (kind == "xoshiro" || kind == "xoshiro256") {
                    fum::xoshiro256 e;
                    if (!(is >> e)) throw KiritoError("Random _setstate_: malformed xoshiro state");
                    st.engine = e;
                } else if (kind == "mersennetwister" || kind == "mt19937") {
                    std::mt19937_64 e;
                    if (!(is >> e)) throw KiritoError("Random _setstate_: malformed mt19937 state");
                    st.engine = e;
                } else {
                    throw KiritoError("Random _setstate_: unknown generator '" + kind + "'");
                }
                return vm.none();
            });
        return Object::getAttr(vm, self, name);
    }
};

class RandomModule : public NativeModule {
public:
    std::string name() const override { return "random"; }
    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();
        // Let serialize/dump reconstruct a Random: build a default one; _setstate_ replaces its
        // engine (with the correct kind derived from the state prefix) below.
        m.vm().registerDeserializer("Random", [](KiritoVM& vm, Handle) -> Handle {
            return vm.alloc(std::make_unique<RandomState>());
        });
        // Random(seed = None, generator = "xoshiro"). The kwarg lets callers pin the
        // Mersenne Twister when they want its longer period or exact-stream compatibility with
        // pre-existing checkpoints; the default (xoshiro) is faster.
        m.fn("Random",
             {{"seed", "", m.vm().none()},
              {"generator", "String", m.vm().makeString("xoshiro")}},
             "Random",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                 Args args(vm, a, "Random");
                 bool useXoshiro = RandomState::parseGenerator(args[1].asStringRef("generator"));
                 uint64_t seed = args[0].isNone()
                                     ? RandomState::systemSeed()
                                     : static_cast<uint64_t>(args[0].asInt("Random seed"));
                 return vm.alloc(std::make_unique<RandomState>(seed, useXoshiro));
             });

        // --- OS-CSPRNG secure random (module-level; distinct from the seedable Random object) ---
        // These draw from the kernel entropy source (getrandom/BCryptGenRandom), so they are
        // unpredictable and suitable for tokens/keys/salts — unlike a seeded Random's PRNG stream.
        m.fn("randombytes", {{"n", "Integer", vm.makeInt(32)}}, "Bytes",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "randombytes");
            return Bytes(vm, secureRandomBytes(args[0].asInt("randombytes n"), "randombytes"));
        });
        m.fn("randomhex", {{"n", "Integer", vm.makeInt(32)}}, "String",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "randomhex");
            return Value(vm, hashing::toHex(secureRandomBytes(args[0].asInt("randomhex n"), "randomhex")));
        });
        m.fn("randomurlsafe", {{"n", "Integer", vm.makeInt(32)}}, "String",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "randomurlsafe");
            // base64url without padding (Python secrets.randomurlsafe semantics).
            return Value(vm, base64Encode(secureRandomBytes(args[0].asInt("randomurlsafe n"), "randomurlsafe"),
                                          /*urlSafe=*/true, /*pad=*/false));
        });
        // randombelow(n) -> uniform Integer in [0, n) from the OS CSPRNG, bias-free via rejection
        // sampling (reject the top partial bucket so every residue class is equally likely).
        m.fn("randombelow", {{"n", "Integer"}}, "Integer",
             [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "randombelow");
            int64_t n = args[0].asInt("randombelow n");
            if (n <= 0) throw KiritoError("randombelow: n must be positive");
            uint64_t un = static_cast<uint64_t>(n);
            uint64_t threshold = (0ULL - un) % un;   // == 2^64 mod n (unsigned wraparound trick)
            uint64_t r;
            do {
                if (!randcompat::fillRandom(&r, sizeof(r)))
                    throw KiritoError("randombelow: OS secure random source unavailable");
            } while (r < threshold);
            return Value(vm, static_cast<int64_t>(r % un));
        });
        // hasentropy() -> Bool: whether the OS cryptographic RNG is currently usable. The secure
        // functions above (and int's isprobableprime/randomprime) THROW if it isn't; probe this
        // first to degrade gracefully. A runtime check (not a build-time flag) — it re-tests each call.
        m.fn("hasentropy", {}, "Bool", [](KiritoVM& vm, std::span<const Handle>) -> Handle {
            unsigned char probe = 0;
            return vm.makeBool(randcompat::fillRandom(&probe, sizeof(probe)));
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
