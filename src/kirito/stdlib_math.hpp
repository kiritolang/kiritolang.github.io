#ifndef KIRITO_STDLIB_MATH_HPP
#define KIRITO_STDLIB_MATH_HPP

#include <cmath>
#include <cstdint>
#include <numbers>
#include <numeric>
#include <span>
#include <string>

#include "builtins.hpp"
#include "native.hpp"

namespace kirito {

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

// Read a numeric argument (Integer or Float) as a double, via the ergonomic Value API. `who` names the function
// and the parameter ("sqrt x"), so a wrong argument says where it went.
inline double mathNum(KiritoVM& vm, Handle h, const std::string& who) {
    return Value(vm, h).asFloat(who.c_str());
}

// The domain errors of every math function, worded alike: "log2: math domain error (got 0.0)".
inline std::string mathDomainError(std::string_view function, std::string_view detail) {
    return std::string(function) + ": math domain error (" + std::string(detail) + ")";
}

// toInt64Checked / doubleFitsInt64 (the shared float→int64 guard) live in builtins.hpp so every
// caller — Integer()/round()/datetime as well as floor/ceil here — routes through one boundary.

// The `math` standard module: constants and the usual functions. Unary functions return Float;
// floor/ceil/factorial/gcd return Integer.
class MathModule : public NativeModule {
public:
    std::string name() const override { return "math"; }

    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();
        m.value("pi", Value(vm, std::numbers::pi));
        m.value("e", Value(vm, std::numbers::e));
        m.value("tau", Value(vm, 2.0 * std::numbers::pi));
        m.value("inf", Value(vm, HUGE_VAL));
        m.value("nan", Value(vm, std::nan("")));

        // `ok` is an optional domain predicate: if the (non-NaN) argument is outside the function's
        // mathematical domain, throw a clear "math domain error" instead of returning NaN/inf rubbish.
        // A NaN argument always passes through (math.sqrt(nan) -> nan), and overflow to
        // inf (e.g. exp(1000)) is a range, not a domain, condition and is left as-is.
        auto unary = [&](const char* nm, double (*f)(double), bool (*ok)(double) = nullptr) {
            m.fn(nm, {{"x", "Number"}}, "Float", [f, ok, nm](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                double x = mathNum(vm, a[0], std::string(nm) + " x");
                if (ok && !std::isnan(x) && !ok(x))
                    throw KiritoError(mathDomainError(nm, "got " + floatToString(x)));
                return Value(vm, f(x));
            });
        };
        // Called inline, not by its address: the compiler's square root is the correctly rounded instruction, while
        // the mingw-w64 C runtime's sqrt() is not (sqrt(0.9999999999999999) gave 1.0 on Windows).
        unary("sqrt", [](double x) { return std::sqrt(x); }, [](double x) { return x >= 0.0; });
        unary("cbrt", std::cbrt);
        unary("sin", std::sin);
        unary("cos", std::cos);
        unary("tan", std::tan);
        unary("asin", std::asin, [](double x) { return x >= -1.0 && x <= 1.0; });
        unary("acos", std::acos, [](double x) { return x >= -1.0 && x <= 1.0; });
        unary("atan", std::atan);
        unary("sinh", std::sinh);
        unary("cosh", std::cosh);
        unary("tanh", std::tanh);
        unary("asinh", std::asinh);
        unary("acosh", std::acosh, [](double x) { return x >= 1.0; });
        unary("atanh", std::atanh, [](double x) { return x > -1.0 && x < 1.0; });
        unary("exp", std::exp);
        unary("expm1", std::expm1);
        unary("log1p", std::log1p, [](double x) { return x > -1.0; });
        unary("log2", std::log2, [](double x) { return x > 0.0; });
        unary("log10", std::log10, [](double x) { return x > 0.0; });
        unary("trunc", std::trunc);
        unary("gamma", std::tgamma, [](double x) { return !(x <= 0.0 && x == std::floor(x)); });   // poles at 0, -1, -2, ...
        unary("lgamma", std::lgamma,   // the same poles; lgamma(-inf) is inf
              [](double x) { return std::isinf(x) || !(x <= 0.0 && x == std::floor(x)); });
        unary("erf", std::erf);
        unary("erfc", std::erfc);

        m.fn("isnan", {{"x", "Number"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, std::isnan(mathNum(vm, a[0], "isnan x")));
        });
        m.fn("isinf", {{"x", "Number"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, std::isinf(mathNum(vm, a[0], "isinf x")));
        });
        m.fn("isfinite", {{"x", "Number"}}, "Bool", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, std::isfinite(mathNum(vm, a[0], "isfinite x")));
        });
        m.fn("copysign", {{"x", "Number"}, {"y", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const double x = mathNum(vm, a[0], "copysign x"), y = mathNum(vm, a[1], "copysign y");
            return Value(vm, std::copysign(x, y));
        });
        m.fn("fmod", {{"x", "Number"}, {"y", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            double x = mathNum(vm, a[0], "fmod x"), y = mathNum(vm, a[1], "fmod y");
            // Domain errors THROW rather than returning a silent NaN (the module-wide policy). fmod is a
            // domain error when the divisor is 0 or the dividend is infinite (both yield NaN in libm);
            // NaN inputs pass through, and fmod(finite, inf)=finite is fine (A13-1).
            if (!std::isnan(x) && !std::isnan(y)) {
                if (y == 0.0) throw KiritoError(mathDomainError("fmod", "divisor is zero"));
                if (std::isinf(x)) throw KiritoError(mathDomainError("fmod", "infinite dividend"));
            }
            return Value(vm, std::fmod(x, y));
        });
        m.fn("lcm", {{"a", "Integer"}, {"b", "Integer"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto get = [&](Handle h) {
                const Object& o = vm.arena().deref(h);
                if (o.kind() != ValueKind::Integer) throw KiritoError("lcm expects Integers");
                return static_cast<const IntVal&>(o).value();
            };
            // Work in unsigned magnitudes: std::abs(INT64_MIN) is UB, and the product can overflow.
            auto mag = [](int64_t v) -> uint64_t {
                return v < 0 ? 0ull - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
            };
            uint64_t x = mag(get(a[0])), y = mag(get(a[1]));
            if (x == 0 || y == 0) return Value(vm, 0);
            uint64_t g = x, h2 = y;
            while (h2) { uint64_t t = g % h2; g = h2; h2 = t; }
            uint64_t prod;
            if (__builtin_mul_overflow(x / g, y, &prod) || prod > static_cast<uint64_t>(INT64_MAX))
                throw KiritoError("lcm result too large for Integer");
            return Value(vm, static_cast<int64_t>(prod));
        });

        m.fn("log", {{"x", "Number"}, {"base", "", vm.none()}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // log(x) is the natural log; log(x, base) changes the base. A None base (the default) is
            // the natural log too. The argument must be > 0 and a given base must be > 0 and != 1.
            double x = mathNum(vm, a[0], "log x");
            if (!std::isnan(x) && x <= 0.0) throw KiritoError(mathDomainError("log", "got " + floatToString(x)));
            if (a.size() < 2 || vm.arena().deref(a[1]).kind() == ValueKind::None)
                return Value(vm, std::log(x));
            double b = mathNum(vm, a[1], "log base");
            if (!std::isnan(b) && (b <= 0.0 || b == 1.0))
                throw KiritoError(mathDomainError("log", "base must be > 0 and != 1, got " + floatToString(b)));
            return Value(vm, std::log(x) / std::log(b));
        });
        m.fn("pow", {{"x", "Number"}, {"y", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const double x = mathNum(vm, a[0], "pow x"), y = mathNum(vm, a[1], "pow y");
            return Value(vm, realPow(x, y));
        });
        m.fn("atan2", {{"y", "Number"}, {"x", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const double y = mathNum(vm, a[0], "atan2 y"), x = mathNum(vm, a[1], "atan2 x");
            return Value(vm, std::atan2(y, x));
        });
        m.fn("hypot", {{"x", "Number"}, {"y", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const double x = mathNum(vm, a[0], "hypot x"), y = mathNum(vm, a[1], "hypot y");
            return Value(vm, std::hypot(x, y));
        });
        m.fn("fabs", {{"x", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, std::fabs(mathNum(vm, a[0], "fabs x")));
        });
        m.fn("degrees", {{"x", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, mathNum(vm, a[0], "degrees x") * (180.0 / std::numbers::pi));
        });
        m.fn("radians", {{"x", "Number"}}, "Float", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return Value(vm, mathNum(vm, a[0], "radians x") * (std::numbers::pi / 180.0));
        });
        m.fn("floor", {{"x", "Number"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (vm.arena().deref(a[0]).kind() == ValueKind::Integer) return a[0];   // exact beyond 2^53 too
            return Value(vm, toInt64Checked(std::floor(mathNum(vm, a[0], "floor x")), "floor"));
        });
        m.fn("ceil", {{"x", "Number"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            if (vm.arena().deref(a[0]).kind() == ValueKind::Integer) return a[0];
            return Value(vm, toInt64Checked(std::ceil(mathNum(vm, a[0], "ceil x")), "ceil"));
        });
        m.fn("factorial", {{"n", "Integer"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const Object& o = vm.arena().deref(a[0]);
            if (o.kind() != ValueKind::Integer) throw KiritoError("factorial expects an Integer");
            int64_t n = static_cast<const IntVal&>(o).value();
            if (n < 0) throw KiritoError("factorial is not defined for negatives");
            int64_t r = 1;
            for (int64_t i = 2; i <= n; ++i)
                if (__builtin_mul_overflow(r, i, &r))  // 21! already exceeds int64
                    throw KiritoError("factorial result too large for Integer");
            return Value(vm, r);
        });
        m.fn("gcd", {{"a", "Integer"}, {"b", "Integer"}}, "Integer", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto get = [&](Handle h) {
                const Object& o = vm.arena().deref(h);
                if (o.kind() != ValueKind::Integer) throw KiritoError("gcd expects Integers");
                return static_cast<const IntVal&>(o).value();
            };
            auto mag = [](int64_t v) -> uint64_t {  // avoid std::abs(INT64_MIN) UB
                return v < 0 ? 0ull - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
            };
            uint64_t x = mag(get(a[0])), y = mag(get(a[1]));
            while (y) { uint64_t t = x % y; x = y; y = t; }
            if (x > static_cast<uint64_t>(INT64_MAX))
                throw KiritoError("gcd result too large for Integer");
            return Value(vm, static_cast<int64_t>(x));
        });
        // prod(iterable[, start]): product of the elements (Integer if all Integer, else Float).
        m.fn("prod", {{"iterable"}, {"start", "", vm.makeInt(1)}}, "Number", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // NB: prod materializes a lazy source (it lives in stdlib_math.hpp, included before runtime.hpp
            // where streamIterate is defined). A lazy source is bounded (the range cap) so this is fine.
            auto items = vm.arena().deref(a[0]).iterate(vm);
            if (!items) throw notIterableError("prod expects an iterable", vm.arena().deref(a[0]).typeName());
            // The Integer factors before the first Float are multiplied exactly, as `*` does, and the Float
            // product starts from that exact value: prod([2**53 + 1, 3, 1.0]) is (2**53 + 1) * 3 * 1.0, rounded
            // once. Only if that Integer prefix overflowed does the Float product start from `approx`, the
            // prefix multiplied in Float arithmetic (where `*` itself would have thrown).
            bool isFloat = false, intOverflow = false;
            double f = 1.0, approx = 1.0;
            // The exact product as sign and magnitude: -2^63 is a result although +2^63 is not.
            uint64_t magnitude = 1;
            bool negative = false;
            auto multiply = [&](int64_t v) {
                if (isFloat) { f *= static_cast<double>(v); return; }
                approx *= static_cast<double>(v);
                negative = negative != (v < 0);
                const uint64_t factor = v < 0 ? 0ull - static_cast<uint64_t>(v) : static_cast<uint64_t>(v);
                // A zero factor makes the result 0 and clears any earlier overflow.
                if (v == 0) { magnitude = 0; intOverflow = false; }
                else if (__builtin_mul_overflow(magnitude, factor, &magnitude)) intOverflow = true;
            };
            auto multiplyFloat = [&](double x) {
                if (!isFloat) {
                    isFloat = true;
                    const double exact = static_cast<double>(magnitude);   // a u64, rounded once
                    f = intOverflow ? approx : (negative && magnitude != 0 ? -exact : exact);   // an Integer 0 has no sign
                }
                f *= x;
            };
            if (a.size() > 1) {
                const Object& s = vm.arena().deref(a[1]);
                if (s.kind() == ValueKind::Float) multiplyFloat(static_cast<const FloatVal&>(s).value());
                else if (s.kind() == ValueKind::Integer) multiply(static_cast<const IntVal&>(s).value());
                else throw KiritoError("prod start must be a number");
            }
            for (Handle h : items.value()) {
                const Object& o = vm.arena().deref(h);
                if (o.kind() == ValueKind::Float) multiplyFloat(static_cast<const FloatVal&>(o).value());
                else if (o.kind() == ValueKind::Integer) multiply(static_cast<const IntVal&>(o).value());
                else throw KiritoError("prod expects numbers");
            }
            // Like its siblings (factorial/comb/perm/lcm), an Integer prod throws on overflow rather
            // than silently wrapping. A Float in the mix makes the result Float (no overflow concept).
            if (isFloat) return Value(vm, f);
            const uint64_t limit = static_cast<uint64_t>(INT64_MAX) + (negative ? 1u : 0u);
            if (intOverflow || magnitude > limit) throw KiritoError("prod result too large for Integer");
            return Value(vm, static_cast<int64_t>(negative ? 0ull - magnitude : magnitude));
        });
        // comb(n, k) / perm(n, k): combinations / partial permutations, computed without overflow
        // for the common small cases (throws if the exact result exceeds int64).
        auto combPerm = [](KiritoVM& vm, std::span<const Handle> a, bool comb) -> Handle {
            const char* who = comb ? "comb" : "perm";
            const std::string tooLarge = std::string(who) + " result too large for Integer";
            const int64_t n = Value(vm, a[0]).asInt(comb ? "comb n" : "perm n");
            // perm(n) (k omitted / None) means perm(n, n) == n!; comb always needs both.
            bool haveK = a.size() > 1 && vm.arena().deref(a[1]).kind() != ValueKind::None;
            int64_t k = haveK || comb ? Value(vm, a[1]).asInt(comb ? "comb k" : "perm k") : n;
            checkCombPermCounts(who, n, k, [](int64_t c) { return c < 0; }, [](int64_t c) { return std::to_string(c); });
            if (k > n) return Value(vm, 0);
            if (comb && k > n - k) k = n - k;  // symmetry: fewer multiplications
            if (!comb) {
                // perm: n * (n-1) * ... * (n-k+1), with overflow checking.
                unsigned long long r = 1;
                for (int64_t i = 0; i < k; ++i)
                    if (__builtin_mul_overflow(r, static_cast<unsigned long long>(n - i), &r))
                        throw KiritoError(tooLarge);
                if (r > static_cast<unsigned long long>(INT64_MAX)) throw KiritoError(tooLarge);
                return Value(vm, static_cast<int64_t>(r));
            }
            // comb: multiply then divide step-by-step so the running value stays the EXACT partial
            // binomial coefficient (always an integer) — avoids overflowing on the full numerator
            // for results that themselves fit in int64 (e.g. comb(30, 15) = 155117520).
            // The running value r stays the EXACT partial binomial C(n-k+i, i), which is monotone up to
            // the final C(n,k) — so if the result fits int64, every partial does too. Only the
            // INTERMEDIATE r*(n-k+i) (before dividing by i) can exceed u64 near the central coefficient
            // (e.g. comb(64,32) whose result 1.83e18 < INT64_MAX). So divide BEFORE multiplying: with
            // g = gcd(r, i), i/g must divide the other factor, and a representable result never overflows.
            unsigned long long r = 1;
            for (int64_t i = 1; i <= k; ++i) {
                const unsigned long long d = static_cast<unsigned long long>(i), g = std::gcd(r, d);
                if (__builtin_mul_overflow(r / g, static_cast<unsigned long long>(n - k + i) / (d / g), &r) ||
                    r > static_cast<unsigned long long>(INT64_MAX))
                    throw KiritoError(tooLarge);
            }
            return Value(vm, static_cast<int64_t>(r));
        };
        m.fn("comb", {{"n", "Integer"}, {"k", "Integer"}}, "Integer", [combPerm](KiritoVM& vm, std::span<const Handle> a) { return combPerm(vm, a, true); });
        m.fn("perm", {{"n", "Integer"}, {"k", "", vm.none()}}, "Integer", [combPerm](KiritoVM& vm, std::span<const Handle> a) { return combPerm(vm, a, false); });  // k optional: perm(n)=n!
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
