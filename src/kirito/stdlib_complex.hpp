#ifndef KIRITO_STDLIB_COMPLEX_HPP
#define KIRITO_STDLIB_COMPLEX_HPP

#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <memory>
#include <numbers>
#include <span>
#include <string>
#include <vector>

#include "builtins.hpp"
#include "collections.hpp"
#include "native.hpp"
#include "tensor.hpp"

namespace kirito {

// The native-binding idiom below re-uses `vm`/`self` as bound-method lambda parameters that
// intentionally shadow the enclosing getAttr/setup `vm`/`self` (same VM, by design). Silence
// -Wshadow for these mechanical bindings; it stays active in the evaluator/parser/lexer core.
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

using cdouble = std::complex<double>;

// Tolerant complex comparison (rel/abs tolerance): |a-b| <= max(reltol*max(|a|,|b|), abstol), with |.|
// the complex magnitude. NaN is never close; a non-equal infinity is never close. Powers the tolerant
// `.compare()` on Complex / ComplexMatrix / Tensor (their `==` is EXACT). Local so this header needn't
// depend on runtime.hpp's floatClose (which is included after the stdlib headers in the umbrella).
inline bool cClose(cdouble a, cdouble b, double relTol, double absTol) {
    if (a == b) return true;  // exact (covers identical infinities)
    if (std::isnan(a.real()) || std::isnan(a.imag()) || std::isnan(b.real()) || std::isnan(b.imag()) ||
        std::isinf(a.real()) || std::isinf(a.imag()) || std::isinf(b.real()) || std::isinf(b.imag()))
        return false;
    double diff = std::abs(a - b);
    return diff <= std::max(relTol * std::max(std::abs(a), std::abs(b)), absTol);
}

// Render a complex value as "a+bi" / "a-bi" (negative zero on the imaginary part normalized away).
// The imaginary part is printed as String(Float) prints it, so its sign is the one String(z.im) shows
// (`0.0-0.0i` for a -0.0 part, as `z.im` is -0.0); "+" is added only when that text has no sign.
inline std::string complexToString(cdouble z) {
    const std::string im = floatToString(z.imag());
    return floatToString(z.real()) + (im.front() == '-' ? "" : "+") + im + "i";
}

// ------------------------------------------------------------------- the Complex number value
class ComplexVal : public NativeClass<ComplexVal> {
public:
    static constexpr const char* kTypeName = "Complex";
    cdouble z;
    bool initialized_ = false;   // guards _setstate_: an established Complex (complex.i too) never changes

    ComplexVal() = default;      // empty shell for serialize/dump reconstruction
    explicit ComplexVal(cdouble v) : z(v), initialized_(true) {}
    ComplexVal(double re, double im) : z(re, im), initialized_(true) {}

    bool truthy() const override { return z != cdouble(0.0, 0.0); }
    std::string str(StringifyCtx&) const override { return complexToString(z); }
    bool equals(const ObjectArena&, const Object& other) const override {
        // EXACT IEEE-754, like scalar Float == (std::complex::== compares real and imag bit-exactly,
        // so NaN never equals anything). For approximate comparison use the .compare() method.
        if (const auto* c = dynamic_cast<const ComplexVal*>(&other))
            return z == c->z;
        // A Complex equals a real number when its imaginary part is zero (so Complex(2,0) == 2).
        if (other.kind() == ValueKind::Integer)
            return z.imag() == 0.0 && intFloatEqual(static_cast<const IntVal&>(other).value(), z.real());
        if (other.kind() == ValueKind::Float)
            return z.imag() == 0.0 && z.real() == static_cast<const FloatVal&>(other).value();
        return false;
    }

    std::vector<std::string> inspectMembers() const override {
        return {"re: Float", "real: Float", "im: Float", "imag: Float",
                "compare(other, reltol = 1e-09, abstol = 0.0) -> Bool", "conjugate() -> Complex",
                "modulus() -> Float", "magnitude() -> Float", "abs() -> Float", "argument() -> Float", "arg() -> Float",
                "phase() -> Float", "norm2() -> Float", "iszero() -> Bool"};
    }

    Handle binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) override;
    Handle unary(KiritoVM& vm, UnOp op, Handle self) override;
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
};

namespace cpx {

// Whether a value reads as a complex number: a Complex, or an Integer or Float on the real axis.
inline bool isComplexOperand(const Object& o) {
    return dynamic_cast<const ComplexVal*>(&o) || o.kind() == ValueKind::Integer || o.kind() == ValueKind::Float;
}
// Read a Complex, Integer or Float as std::complex<double> (numbers sit on the real axis). `who` names the function and
// the parameter, as Value::asFloat's does: "exp z expected a Complex or a number, got 'String'".
inline cdouble asComplex(KiritoVM& vm, Handle h, std::string_view who) {
    const Object& o = vm.arena().deref(h);
    if (const auto* c = dynamic_cast<const ComplexVal*>(&o)) return c->z;
    if (o.kind() == ValueKind::Integer) return cdouble(static_cast<double>(static_cast<const IntVal&>(o).value()), 0.0);
    if (o.kind() == ValueKind::Float) return cdouble(static_cast<const FloatVal&>(o).value(), 0.0);
    throw KiritoError(std::string(who) + " expected a Complex or a number, got '" + o.typeName() + "'");
}

inline Handle make(KiritoVM& vm, cdouble z) { return vm.alloc(std::make_unique<ComplexVal>(z)); }

// Complex exponentiation with the singularities handled explicitly: zero to a negative or
// non-real power throws (`0j ** -1` / `0j ** 1j` is a domain error; std::pow would emit inf/nan),
// while `0 ** 0 == 1` (matching Kirito's scalar `0 ** 0`; std::pow gives nan).
// A whole real exponent of at most kMaxSquaringExponent multiplies by repeated squaring, as CPython does:
// exact for small Gaussian integers (i ** 2 == -1), where std::pow's exp(w * log z) is not. Other powers go
// through std::pow.
inline void checkPow(cdouble base, cdouble exp) {
    if (base == cdouble(0.0, 0.0) && (exp.real() < 0.0 || exp.imag() != 0.0))
        throw KiritoError("complex pow: zero to a negative or complex power");
}
constexpr double kMaxSquaringExponent = 100.0;
inline cdouble powBySquaring(cdouble base, unsigned exponent) {
    cdouble result(1.0, 0.0);
    for (; exponent != 0; exponent >>= 1) {
        if (exponent & 1u) result *= base;
        if (exponent > 1u) base *= base;
    }
    return result;
}
inline cdouble cpow(cdouble base, cdouble exp) {
    checkPow(base, exp);
    const double w = exp.real();
    const bool wholeAndSmall =
        exp.imag() == 0.0 && w == std::trunc(w) && std::fabs(w) <= kMaxSquaringExponent;
    if (!wholeAndSmall) return std::pow(base, exp);
    const cdouble power = powBySquaring(base, static_cast<unsigned>(std::fabs(w)));   // 0 ** 0 == 1
    return w < 0.0 ? tensor::complexQuotient(cdouble(1.0, 0.0), power) : power;
}

}  // namespace cpx

inline Handle ComplexVal::binary(KiritoVM& vm, BinOp op, Handle, Handle rhs) {
    // Equality is handled by the evaluator via equals(); ordering is undefined for complex numbers.
    if (op == BinOp::Lt || op == BinOp::Le || op == BinOp::Gt || op == BinOp::Ge)
        throw KiritoError("complex numbers are not ordered (no <, <=, >, >=)");
    if (!cpx::isComplexOperand(vm.arena().deref(rhs)))
        throw unsupportedBinaryError("Complex", op, vm.arena().deref(rhs).typeName());
    const cdouble b = cpx::asComplex(vm, rhs, "Complex arithmetic");
    switch (op) {
        case BinOp::Add: { return cpx::make(vm, z + b); } break;
        case BinOp::Sub: { return cpx::make(vm, z - b); } break;
        case BinOp::Mul: { return cpx::make(vm, z * b); } break;
        case BinOp::Div: {
            if (b == cdouble(0.0, 0.0)) throw KiritoError("complex division by zero");
            return cpx::make(vm, tensor::complexQuotient(z, b));
        } break;
        case BinOp::Pow: { return cpx::make(vm, cpx::cpow(z, b)); } break;
        case BinOp::Eq: { return vm.makeBool(z == b); } break;   // EXACT (std::complex::==); .compare() for tolerance
        case BinOp::Ne: { return vm.makeBool(z != b); } break;
        default: { } break;
    }
    throw unsupportedBinaryError("Complex", op, vm.arena().deref(rhs).typeName());
}

inline Handle ComplexVal::unary(KiritoVM& vm, UnOp op, Handle) {
    if (op == UnOp::Neg) return cpx::make(vm, -z);
    throw unsupportedUnaryError("Complex", op);
}

inline Handle ComplexVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    auto self_z = [](KiritoVM& vm, Handle self) -> cdouble {
        return static_cast<ComplexVal&>(vm.arena().deref(self)).z;
    };
    auto bind = [&](const char* nm, NativeFn fn) {
        return makeMethod(vm, nm, {}, std::move(fn), std::vector<Handle>{self});
    };
    if (name == "re" || name == "real") return vm.makeFloat(z.real());
    if (name == "im" || name == "imag") return vm.makeFloat(z.imag());
    // .compare(other, reltol=1e-9, abstol=0.0) -> Bool — tolerant comparison (rel/abs tolerance), since
    // `==` is now exact. Signatured so it takes keyword args/defaults and shows under inspect.
    if (name == "compare") {
        RootScope rs(vm);
        return vm.alloc(std::make_unique<NativeFunction>(
            "compare", toleranceSig(vm, rs), "Bool",
            [self](KiritoVM& v, std::span<const Handle> a) -> Handle {
                cdouble me = static_cast<ComplexVal&>(v.arena().deref(self)).z;
                cdouble other = cpx::asComplex(v, a[0], "compare other");
                const Tolerances tol = checkedTolerances(v, a[1], a[2]);
                return v.makeBool(cClose(me, other, tol.rel, tol.abs));
            },
            std::vector<Handle>{self}));
    }
    if (name == "conjugate") return bind("conjugate", [self, self_z](KiritoVM& vm, std::span<const Handle>) { return cpx::make(vm, std::conj(self_z(vm, self))); });
    if (name == "modulus" || name == "magnitude" || name == "abs")
        return bind("modulus", [self, self_z](KiritoVM& vm, std::span<const Handle>) { return vm.makeFloat(std::abs(self_z(vm, self))); });
    if (name == "argument" || name == "arg" || name == "phase")
        return bind("argument", [self, self_z](KiritoVM& vm, std::span<const Handle>) { return vm.makeFloat(std::arg(self_z(vm, self))); });
    if (name == "norm2")
        return bind("norm2", [self, self_z](KiritoVM& vm, std::span<const Handle>) { return vm.makeFloat(std::norm(self_z(vm, self))); });
    if (name == "iszero")  // a near-zero predicate (deliberately tolerant, unlike exact ==)
        return bind("iszero", [self, self_z](KiritoVM& vm, std::span<const Handle>) { return vm.makeBool(std::norm(self_z(vm, self)) < 1e-20); });
    // --- serialization (serialize / dump): a Complex round-trips as [re, im]. ---
    if (name == "_getstate_")
        return bind("_getstate_", [self, self_z](KiritoVM& vm, std::span<const Handle>) -> Handle {
            cdouble v = self_z(vm, self);
            List st(vm); st.push(v.real()); st.push(v.imag());
            return st.handle();
        });
    if (name == "_setstate_")
        return makeMethod(vm, "_setstate_", {"state"}, [self](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args(vm, a, "_setstate_").require(1);
            auto& c = static_cast<ComplexVal&>(vm.arena().deref(self));
            if (c.initialized_)
                throw KiritoError("Complex _setstate_: cannot re-initialize an established Complex (it is immutable once "
                                  "built)");
            auto items = Value(vm, a[0]).items();
            if (items.size() != 2) throw KiritoError("Complex _setstate_: malformed state");
            // Named locals sequence the checks: a function's arguments are evaluated in an unspecified order, so
            // with both parts bad the error would name `im` under one compiler and `re` under another.
            const double re = items[0].asFloat("Complex _setstate_ re");
            const double im = items[1].asFloat("Complex _setstate_ im");
            const cdouble z = cdouble(re, im);
            static_cast<ComplexVal&>(vm.arena().deref(self)).z = z;
            static_cast<ComplexVal&>(vm.arena().deref(self)).initialized_ = true;
            return vm.none();
        }, std::vector<Handle>{self});
    return Object::getAttr(vm, self, name);
}

// ------------------------------------------------------------------- the complex Matrix value
// A dense complex matrix: a rank-2 `tensor::Tensor<cdouble>`. Its operations are the tensor engine's
// — the same code that backs the real `matrix`, instantiated for std::complex<double>.
class ComplexMatrixVal : public NativeClass<ComplexMatrixVal> {
public:
    static constexpr const char* kTypeName = "ComplexMatrix";
    tensor::Tensor<cdouble> t;  // t.shape == {rows, cols}

    ComplexMatrixVal() : t(tensor::Shape{0, 0}) {}
    ComplexMatrixVal(std::size_t r, std::size_t c, cdouble fill = cdouble(0.0, 0.0))
        : t(tensor::Shape{r, c}, fill) {}
    explicit ComplexMatrixVal(tensor::Tensor<cdouble> tt) : t(std::move(tt)) {}
    std::size_t nativeBytes() const override { return t.data.capacity() * sizeof(cdouble); }

    std::size_t rows() const { return t.shape.empty() ? 0 : t.shape[0]; }
    std::size_t cols() const { return t.shape.size() < 2 ? 0 : t.shape[1]; }
    std::vector<cdouble>& data() { return t.data; }
    const std::vector<cdouble>& data() const { return t.data; }
    cdouble& at(std::size_t r, std::size_t c) { return t.data[r * cols() + c]; }
    cdouble at(std::size_t r, std::size_t c) const { return t.data[r * cols() + c]; }

    // A ComplexMatrix with one dimension == 1 is a vector (row 1×n or column n×1).
    bool isVector() const { return rows() == 1 || cols() == 1; }

    std::string str(StringifyCtx&) const override {
        std::string s = "[";
        for (std::size_t r = 0; r < rows(); ++r) {
            if (r) s += ", ";
            s += "[";
            for (std::size_t c = 0; c < cols(); ++c) {
                if (c) s += ", ";
                s += complexToString(at(r, c));
            }
            s += "]";
        }
        return s + "]";
    }
    bool equals(const ObjectArena&, const Object& other) const override {
        // EXACT (same shape, every element bit-equal), like scalar Complex/Float ==. NaN never equal.
        // For a tolerant compare of computed matrices use `.compare(other, reltol, abstol)`.
        const auto* m = dynamic_cast<const ComplexMatrixVal*>(&other);
        if (!m || m->t.shape != t.shape) return false;
        for (std::size_t i = 0; i < t.data.size(); ++i)
            if (t.data[i] != m->t.data[i]) return false;
        return true;
    }
    std::vector<std::string> inspectMembers() const override {
        return {"rows() -> Integer", "cols() -> Integer", "shape() -> List",
                "compare(other, reltol = 1e-09, abstol = 0.0) -> Bool",
                "get(row, col) -> Complex", "set(row, col, value)", "row(i) -> List",
                "transpose() -> ComplexMatrix", "conjugate() -> ComplexMatrix",
                "hermitian() -> ComplexMatrix", "conjugatetranspose() -> ComplexMatrix", "determinant() -> Complex",
                "inverse() -> ComplexMatrix", "trace() -> Complex", "apply(fn) -> ComplexMatrix",
                "dot(other) -> Complex", "cross(other) -> ComplexMatrix", "norm() -> Float"};
    }

    Handle binary(KiritoVM& vm, BinOp op, Handle self, Handle rhs) override;
    Handle getAttr(KiritoVM& vm, Handle self, std::string_view name) override;
    Handle getItem(KiritoVM& vm, std::span<const Handle> keys) override;
    void setItem(KiritoVM& vm, std::span<const Handle> keys, Handle value) override;

    // An index argument: an Integer, checked against its axis by inRange once every index has its type checked.
    static int64_t indexOf(KiritoVM& vm, Handle h) {
        const Object& o = vm.arena().deref(h);
        if (o.kind() != ValueKind::Integer) throw KiritoError("ComplexMatrix index must be Integer");
        return static_cast<const IntVal&>(o).value();
    }
    // `index` along `axis` (0: rows, 1: columns), refused with the index and the shape; `what` names the index.
    std::size_t inRange(int64_t index, std::size_t axis, const char* what = "ComplexMatrix") const {
        if (index < 0 || static_cast<uint64_t>(index) >= t.shape[axis])
            throw KiritoError(tensor::indexOutOfRange(what, index, axis, t.shape));
        return static_cast<std::size_t>(index);
    }
};

namespace cpx {

inline constexpr std::size_t kMaxElems = 16ull * 1024 * 1024;
// 64-bit dimensions, so that a user request is checked, and named, before it is narrowed to size_t (toSize saturates).
inline void requireMatrixSize(uint64_t r, uint64_t c) {
    if (c != 0 && r > kMaxElems / c) throw KiritoError(tensor::matrixTooLarge("ComplexMatrix", r, c, kMaxElems));
}
inline std::unique_ptr<ComplexMatrixVal> makeMatrix(std::size_t r, std::size_t c, cdouble fill = cdouble(0.0, 0.0)) {
    requireMatrixSize(r, c);
    return std::make_unique<ComplexMatrixVal>(r, c, fill);
}
inline std::unique_ptr<ComplexMatrixVal> fromTensor(tensor::Tensor<cdouble> tt) {
    if (tt.ndim() == 2) requireMatrixSize(tt.shape[0], tt.shape[1]);
    return std::make_unique<ComplexMatrixVal>(std::move(tt));
}

// Determinant (Gaussian elimination) and inverse come from the shared tensor engine;
// these wrappers add the ComplexMatrix-specific square check and translate engine errors.
inline cdouble determinant(const ComplexMatrixVal& m) {
    if (m.rows() != m.cols()) throw KiritoError("determinant requires a square ComplexMatrix");
    try { return tensor::determinant(m.t); }                          // translate the engine error, as `inverse` does
    catch (const tensor::TensorError& e) { throw KiritoError(e.what()); }
}
inline std::unique_ptr<ComplexMatrixVal> inverse(const ComplexMatrixVal& m) {
    if (m.rows() != m.cols()) throw KiritoError("inverse requires a square ComplexMatrix");
    try { return fromTensor(tensor::inverse(m.t)); }
    catch (const tensor::TensorError& e) { throw KiritoError(e.what()); }
}

}  // namespace cpx

inline Handle ComplexMatrixVal::binary(KiritoVM& vm, BinOp op, Handle, Handle rhs) {
    const Object& b = vm.arena().deref(rhs);
    const auto* other = dynamic_cast<const ComplexMatrixVal*>(&b);
    try {
        if (op == BinOp::Add || op == BinOp::Sub) {
            if (!other || other->t.shape != t.shape)
                throw KiritoError("ComplexMatrix +/- requires matrices of equal shape");
            return vm.alloc(cpx::fromTensor(op == BinOp::Add ? tensor::add(t, other->t)
                                                            : tensor::sub(t, other->t)));
        }
        if (op == BinOp::Mul) {
            if (other) {  // matrix product (the inner product of two vectors is `u.dot(v)`, not `u * v`)
                if (cols() != other->rows()) throw KiritoError("ComplexMatrix multiply: inner dimensions differ");
                cpx::requireMatrixSize(rows(), other->cols());   // before the product is computed
                return vm.alloc(cpx::fromTensor(tensor::matmul(t, other->t)));
            }
            if (!cpx::isComplexOperand(b)) throw unsupportedBinaryError("ComplexMatrix", op, b.typeName());
            const cdouble s = cpx::asComplex(vm, rhs, "ComplexMatrix scalar");
            return vm.alloc(cpx::fromTensor(tensor::scalarOp(t, s, '*')));
        }
    } catch (const tensor::TensorError& e) {
        throw KiritoError(e.what());
    }
    throw unsupportedBinaryError("ComplexMatrix", op, vm.arena().deref(rhs).typeName());
}

inline Handle ComplexMatrixVal::getItem(KiritoVM& vm, std::span<const Handle> keys) {
    if (keys.size() == 1) {  // a whole row, as a List of Complex
        const std::size_t r = inRange(indexOf(vm, keys[0]), 0, "ComplexMatrix row");
        RootScope rs(vm);
        auto list = std::make_unique<ListVal>();
        for (std::size_t c = 0; c < cols(); ++c) list->elems.push_back(rs.add(cpx::make(vm, at(r, c))));
        return vm.alloc(std::move(list));
    }
    if (keys.size() == 2) {  // a single element
        const int64_t row = indexOf(vm, keys[0]), col = indexOf(vm, keys[1]);
        const std::size_t r = inRange(row, 0), c = inRange(col, 1);
        return cpx::make(vm, at(r, c));
    }
    throw KiritoError("ComplexMatrix index needs 1 (row) or 2 (element) indices");
}

inline void ComplexMatrixVal::setItem(KiritoVM& vm, std::span<const Handle> keys, Handle value) {
    if (keys.size() != 2) throw KiritoError("ComplexMatrix element assignment needs two indices: m[i, j] = v");
    const int64_t row = indexOf(vm, keys[0]), col = indexOf(vm, keys[1]);
    const std::size_t r = inRange(row, 0), c = inRange(col, 1);
    at(r, c) = cpx::asComplex(vm, value, "ComplexMatrix element");
}

inline Handle ComplexMatrixVal::getAttr(KiritoVM& vm, Handle self, std::string_view name) {
    auto self_m = [](KiritoVM& vm, Handle self) -> ComplexMatrixVal& {
        return static_cast<ComplexMatrixVal&>(vm.arena().deref(self));
    };
    auto bind = [&](const char* nm, std::vector<std::string> params, NativeFn fn) {
        return makeMethod(vm, nm, std::move(params), std::move(fn), std::vector<Handle>{self});
    };
    auto idx = [](KiritoVM& vm, Handle h) -> int64_t { return ComplexMatrixVal::indexOf(vm, h); };
    if (name == "rows") return bind("rows", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) { return vm.makeInt(static_cast<int64_t>(self_m(vm, self).rows())); });
    if (name == "cols") return bind("cols", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) { return vm.makeInt(static_cast<int64_t>(self_m(vm, self).cols())); });
    if (name == "shape") return bind("shape", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) -> Handle {
        auto& m = self_m(vm, self);
        // rows()/cols() past the small-int intern range allocate, and the List is not arena-reachable
        // until the alloc below — root them, or the second collects the first. (v1.15 A19-1.)
        RootScope rs(vm);
        auto list = std::make_unique<ListVal>();
        list->elems.push_back(rs.add(vm.makeInt(static_cast<int64_t>(m.rows()))));
        list->elems.push_back(rs.add(vm.makeInt(static_cast<int64_t>(m.cols()))));
        return vm.alloc(std::move(list));
    });
    // compare(other, reltol=1e-9, abstol=0.0) -> Bool — tolerant whole-matrix comparison (cClose
    // per element), since `==` is now exact. Signatured: keyword args/defaults + inspect.
    if (name == "compare") {
        RootScope rs(vm);
        return vm.alloc(std::make_unique<NativeFunction>(
            "compare", toleranceSig(vm, rs), "Bool",
            [self](KiritoVM& v, std::span<const Handle> a) -> Handle {
                auto& m = static_cast<ComplexMatrixVal&>(v.arena().deref(self));
                const auto* o = dynamic_cast<const ComplexMatrixVal*>(&v.arena().deref(a[0]));
                if (!o) throw KiritoError("compare expects a ComplexMatrix");
                const Tolerances tol = checkedTolerances(v, a[1], a[2]);
                if (o->t.shape != m.t.shape) return v.makeBool(false);
                for (std::size_t i = 0; i < m.t.data.size(); ++i)
                    if (!cClose(m.t.data[i], o->t.data[i], tol.rel, tol.abs)) return v.makeBool(false);
                return v.makeBool(true);
            },
            std::vector<Handle>{self}));
    }
    if (name == "get") return bind("get", {"row", "col"}, [self, self_m, idx](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args(vm, a, "get").require(2);
        auto& m = self_m(vm, self);
        const int64_t row = idx(vm, a[0]), col = idx(vm, a[1]);
        const std::size_t r = m.inRange(row, 0), c = m.inRange(col, 1);
        return cpx::make(vm, m.at(r, c));
    });
    if (name == "set") return bind("set", {"row", "col", "value"}, [self, self_m, idx](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args(vm, a, "set").require(3);
        auto& m = self_m(vm, self);
        const int64_t row = idx(vm, a[0]), col = idx(vm, a[1]);
        const std::size_t r = m.inRange(row, 0), c = m.inRange(col, 1);
        m.at(r, c) = cpx::asComplex(vm, a[2], "ComplexMatrix element");
        return vm.none();
    });
    if (name == "row") return bind("row", {"i"}, [self, self_m, idx](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args(vm, a, "row").require(1);
        auto& m = self_m(vm, self);
        const std::size_t r = m.inRange(idx(vm, a[0]), 0, "ComplexMatrix row");   // getItem's text
        RootScope rs(vm);
        auto list = std::make_unique<ListVal>();
        for (std::size_t c = 0; c < m.cols(); ++c) list->elems.push_back(rs.add(cpx::make(vm, m.at(r, c))));
        return vm.alloc(std::move(list));
    });
    if (name == "transpose") return bind("transpose", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) -> Handle {
        auto& m = self_m(vm, self);
        auto t = cpx::makeMatrix(m.cols(), m.rows());
        for (std::size_t r = 0; r < m.rows(); ++r)
            for (std::size_t c = 0; c < m.cols(); ++c) t->at(c, r) = m.at(r, c);
        return vm.alloc(std::move(t));
    });
    if (name == "conjugate") return bind("conjugate", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) -> Handle {
        auto& m = self_m(vm, self);
        auto out = cpx::makeMatrix(m.rows(), m.cols());
        for (std::size_t i = 0; i < m.data().size(); ++i) out->data()[i] = std::conj(m.data()[i]);
        return vm.alloc(std::move(out));
    });
    // hermitian / conjugate transpose: (M*)^T
    if (name == "hermitian" || name == "conjugatetranspose") return bind("hermitian", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) -> Handle {
        auto& m = self_m(vm, self);
        auto t = cpx::makeMatrix(m.cols(), m.rows());
        for (std::size_t r = 0; r < m.rows(); ++r)
            for (std::size_t c = 0; c < m.cols(); ++c) t->at(c, r) = std::conj(m.at(r, c));
        return vm.alloc(std::move(t));
    });
    if (name == "determinant") return bind("determinant", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) { return cpx::make(vm, cpx::determinant(self_m(vm, self))); });
    if (name == "inverse") return bind("inverse", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) { return vm.alloc(cpx::inverse(self_m(vm, self))); });
    if (name == "trace") return bind("trace", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) -> Handle {
        auto& m = self_m(vm, self);
        if (m.rows() != m.cols()) throw KiritoError("trace requires a square ComplexMatrix");
        cdouble s(0.0, 0.0);
        for (std::size_t i = 0; i < m.rows(); ++i) s += m.at(i, i);
        return cpx::make(vm, s);
    });
    // apply(fn): map fn over every element, returning a new ComplexMatrix (the element-wise map).
    if (name == "apply") return bind("apply", {"fn"}, [self, self_m](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args(vm, a, "apply").require(1);
        Handle fn = a[0];
        auto& m = self_m(vm, self);
        auto out = cpx::makeMatrix(m.rows(), m.cols());
        const std::vector<cdouble> source = m.data();   // a copy: `fn` may resize this very matrix
        for (std::size_t i = 0; i < source.size(); ++i) {
            RootScope rs(vm);
            std::array<Handle, 1> args{rs.add(cpx::make(vm, source[i]))};
            out->data()[i] = cpx::asComplex(vm, vm.arena().deref(fn).call(vm, args), "apply result");
        }
        return vm.alloc(std::move(out));
    });
    // --- vector operations (a ComplexMatrix with one dimension == 1 is a vector) ---
    if (name == "dot") return bind("dot", {"other"}, [self, self_m](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args(vm, a, "dot").require(1);
        auto& m = self_m(vm, self);
        const auto* o = dynamic_cast<const ComplexMatrixVal*>(&vm.arena().deref(a[0]));
        if (!o) throw KiritoError("dot expects a ComplexMatrix vector");
        if (!m.isVector() || !o->isVector()) throw KiritoError("dot requires vectors (a 1×n or n×1 ComplexMatrix)");
        if (m.data().size() != o->data().size()) throw KiritoError("dot requires vectors of equal length");
        cdouble acc(0.0, 0.0);  // Hermitian inner product: sum conj(a_i)·b_i
        for (std::size_t i = 0; i < m.data().size(); ++i) acc += std::conj(m.data()[i]) * o->data()[i];
        return cpx::make(vm, acc);
    });
    if (name == "cross") return bind("cross", {"other"}, [self, self_m](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args(vm, a, "cross").require(1);
        auto& m = self_m(vm, self);
        const auto* o = dynamic_cast<const ComplexMatrixVal*>(&vm.arena().deref(a[0]));
        if (!o) throw KiritoError("cross expects a ComplexMatrix vector");
        if (!m.isVector() || !o->isVector() || m.data().size() != 3 || o->data().size() != 3)
            throw KiritoError("cross is only defined for two 3-element vectors");
        const auto& u = m.data(); const auto& v = o->data();
        auto r = cpx::makeMatrix(m.rows(), m.cols());  // keep this vector's orientation
        r->data() = {u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]};
        return vm.alloc(std::move(r));
    });
    if (name == "norm") return bind("norm", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) -> Handle {
        auto& m = self_m(vm, self);  // Euclidean / Frobenius 2-norm: sqrt(sum |z_i|²) -> Float
        return vm.makeFloat(tensor::euclideanNorm(
            m.data(), [](const cdouble& z) { return std::norm(z); }, [](const cdouble& z) { return std::abs(z); },
            [](const cdouble& z, double f) { return cdouble(z.real() / f, z.imag() / f); }));
    });
    // --- serialization (serialize / dump): round-trips as [rows, cols, [[re, im], ...]]. ---
    if (name == "_getstate_") return bind("_getstate_", {}, [self, self_m](KiritoVM& vm, std::span<const Handle>) -> Handle {
        auto& m = self_m(vm, self);
        List st(vm);
        st.push(static_cast<int64_t>(m.rows()));
        st.push(static_cast<int64_t>(m.cols()));
        List data(vm);
        for (const cdouble& z : m.data()) { List p(vm); p.push(z.real()); p.push(z.imag()); data.push(p); }
        st.push(data);
        return st.handle();
    });
    if (name == "_setstate_") return bind("_setstate_", {"state"}, [self, self_m](KiritoVM& vm, std::span<const Handle> a) -> Handle {
        Args(vm, a, "_setstate_").require(1);
        auto& m = self_m(vm, self);
        auto items = Value(vm, a[0]).items();
        if (items.size() < 3) throw KiritoError("ComplexMatrix _setstate_: malformed state");
        auto r64 = items[0].asInt("ComplexMatrix _setstate_ rows"), c64 = items[1].asInt("ComplexMatrix _setstate_ cols");
        if (r64 < 0 || c64 < 0) throw KiritoError("ComplexMatrix _setstate_: dimensions must be non-negative");
        cpx::requireMatrixSize(static_cast<uint64_t>(r64), static_cast<uint64_t>(c64));
        const std::size_t r = toSize(r64);
        const std::size_t c = toSize(c64);
        std::vector<cdouble> data;
        for (Value e : items[2].items()) {
            auto p = e.items();   // guard: a corrupt/hand-crafted state could give a short pair
            if (p.size() < 2) throw KiritoError("ComplexMatrix _setstate_: element must be [re, im]");
            const double re = p[0].asFloat("ComplexMatrix _setstate_ re");   // sequenced: the first bad part is the one named
            data.push_back(cdouble(re, p[1].asFloat("ComplexMatrix _setstate_ im")));
        }
        if (data.size() != r * c) throw KiritoError("ComplexMatrix _setstate_: data size does not match shape");
        m.t = tensor::Tensor<cdouble>(tensor::Shape{r, c}, std::move(data));
        return vm.none();
    });
    return Object::getAttr(vm, self, name);
}

// ------------------------------------------------------------------------------- the module
class ComplexModule : public NativeModule {
public:
    std::string name() const override { return "complex"; }

    void setup(ModuleBuilder& m) override {
        KiritoVM& vm = m.vm();

        // Let serialize/dump reconstruct Complex / ComplexMatrix: build an empty one; _setstate_ fills it.
        vm.registerDeserializer("Complex", [](KiritoVM& v, Handle) -> Handle {
            return v.alloc(std::make_unique<ComplexVal>());
        });
        vm.registerDeserializer("ComplexMatrix", [](KiritoVM& v, Handle) -> Handle {
            return v.alloc(std::make_unique<ComplexMatrixVal>());
        });

        // Constructors. Complex(re[, im]); of(re, im); real(re); the unit imaginary i.
        m.fn("Complex", {{"re", "Number"}, {"im", "", vm.makeInt(0)}}, "Complex", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "Complex");
            double re = args[0].asFloat("Complex re");
            double im = args.size() > 1 ? args[1].asFloat("Complex im") : 0.0;
            return vm.alloc(std::make_unique<ComplexVal>(re, im));
        });
        m.fn("of", {{"re", "Number"}, {"im", "Number"}}, "Complex", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "of");
            const double re = args[0].asFloat("of re");   // sequenced: the first bad argument is the one named
            const double im = args[1].asFloat("of im");
            return vm.alloc(std::make_unique<ComplexVal>(re, im));
        });
        m.fn("real", {{"re", "Number"}}, "Complex", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            return vm.alloc(std::make_unique<ComplexVal>(Args(vm, a, "real")[0].asFloat("real re"), 0.0));
        });
        // polar(r, theta) -> r·(cos θ + i sin θ); rect == Complex. A non-finite rho/theta drives
        // std::polar to silent NaN garbage (and is UB), so reject those as a domain error. A negative
        // finite rho is left alone — it yields the natural r·(cosθ, sinθ) and is a tested case.
        m.fn("polar", {{"r", "Number"}, {"theta", "Number"}}, "Complex", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "polar");
            double r = args[0].asFloat("polar r"), theta = args[1].asFloat("polar theta");
            if (!std::isfinite(r) || !std::isfinite(theta)) throw KiritoError("math domain error (polar requires finite modulus and angle)");
            return cpx::make(vm, std::polar(r, theta));
        });
        m.value("zero", cpx::make(vm, cdouble(0.0, 0.0)));
        m.value("one", cpx::make(vm, cdouble(1.0, 0.0)));
        m.value("i", cpx::make(vm, cdouble(0.0, 1.0)));
        // pi/e/tau are real-axis constants with no Complex-specific value over math.pi/e/tau —
        // use those (single source of truth) rather than a duplicate copy here.

        // Scalar reductions: modulus/abs, phase/argument, norm2, conjugate. `abs`/`argument` are
        // aliases of `modulus`/`phase` (one shared impl registered under both names — single source
        // of truth, matching the ComplexVal::getAttr method-alias pattern above).
        // One registration per name, so the argument error names the function called ("abs z expected ...").
        auto real = [&](const char* nm, double (*f)(const cdouble&)) {
            m.fn(nm, {{"z"}}, "Float", [f, nm](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                return Value(vm, f(cpx::asComplex(vm, a[0], std::string(nm) + " z")));
            });
        };
        real("modulus", [](const cdouble& z) { return std::abs(z); });
        real("abs", [](const cdouble& z) { return std::abs(z); });
        real("phase", [](const cdouble& z) { return std::arg(z); });
        real("argument", [](const cdouble& z) { return std::arg(z); });
        real("norm2", [](const cdouble& z) { return std::norm(z); });
        m.fn("conjugate", {{"z"}}, "Complex", [](KiritoVM& vm, std::span<const Handle> a) -> Handle { return cpx::make(vm, std::conj(cpx::asComplex(vm, a[0], "conjugate z"))); });

        // Analytic functions — the complex extensions of the `math` module's transcendental set.
        // Each accepts a Complex or a real number and returns a Complex. `bad` is an optional domain
        // predicate (a non-capturing lambda → function pointer): when it returns a message, throw it
        // instead of letting std:: emit silent inf/nan at a true singularity. Like the `math` module,
        // Kirito's complex analytic functions throw at exactly the genuine singularities — log/log10 of
        // zero, atanh of ±1 — while remaining defined on the rest of the plane (e.g. sqrt(-1)=i,
        // log(-1)=iπ, asin(2), acosh(0) are all valid and must NOT throw).
        auto unary = [&](const char* nm, cdouble (*f)(const cdouble&), const char* (*bad)(const cdouble&) = nullptr) {
            m.fn(nm, {{"z"}}, "Complex", [f, bad, nm](KiritoVM& vm, std::span<const Handle> a) -> Handle {
                const cdouble z = cpx::asComplex(vm, a[0], std::string(nm) + " z");
                if (bad) { const char* msg = bad(z); if (msg) throw KiritoError(std::string(nm) + ": " + msg); }
                return cpx::make(vm, f(z));
            });
        };
        auto logZero = [](const cdouble& z) -> const char* {
            return z == cdouble(0.0, 0.0) ? "math domain error (logarithm of zero)" : nullptr;
        };
        unary("exp", [](const cdouble& z) { return std::exp(z); });
        unary("log", [](const cdouble& z) { return std::log(z); }, logZero);
        unary("log10", [](const cdouble& z) { return std::log10(z); }, logZero);
        unary("sqrt", [](const cdouble& z) { return std::sqrt(z); });
        unary("sin", [](const cdouble& z) { return std::sin(z); });
        unary("cos", [](const cdouble& z) { return std::cos(z); });
        unary("tan", [](const cdouble& z) { return std::tan(z); });
        unary("asin", [](const cdouble& z) { return std::asin(z); });
        unary("acos", [](const cdouble& z) { return std::acos(z); });
        unary("atan", [](const cdouble& z) { return std::atan(z); },
              [](const cdouble& z) -> const char* {   // poles at ±i (mirror atanh's ±1 guard)
                  return (z == cdouble(0.0, 1.0) || z == cdouble(0.0, -1.0))
                             ? "math domain error (atan of ±i)" : nullptr;
              });
        unary("sinh", [](const cdouble& z) { return std::sinh(z); });
        unary("cosh", [](const cdouble& z) { return std::cosh(z); });
        unary("tanh", [](const cdouble& z) { return std::tanh(z); });
        unary("asinh", [](const cdouble& z) { return std::asinh(z); });
        unary("acosh", [](const cdouble& z) { return std::acosh(z); });
        unary("atanh", [](const cdouble& z) { return std::atanh(z); },
              [](const cdouble& z) -> const char* {
                  return (z == cdouble(1.0, 0.0) || z == cdouble(-1.0, 0.0))
                             ? "math domain error (atanh of ±1)" : nullptr;
              });
        // pow(z, w) and a cube root (no std::cbrt for complex; use the principal value). Zero thrown
        // to a negative or non-real power is a singularity (a domain error there).
        m.fn("pow", {{"z"}, {"w"}}, "Complex", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            const cdouble z = cpx::asComplex(vm, a[0], "pow z");   // sequenced: the first bad argument is the one named
            return cpx::make(vm, cpx::cpow(z, cpx::asComplex(vm, a[1], "pow w")));
        });
        m.fn("cbrt", {{"z"}}, "Complex", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            // std::pow takes 0 through exp(log 0 / 3), whose zero signs C leaves unspecified: the root of a zero
            // is exactly 0+0i, as sqrt's is.
            const cdouble z = cpx::asComplex(vm, a[0], "cbrt z");
            if (z == cdouble(0.0, 0.0)) return cpx::make(vm, cdouble(0.0, 0.0));
            return cpx::make(vm, std::pow(z, cdouble(1.0 / 3.0, 0.0)));
        });

        // -------- complex matrices --------
        // Matrix(rows) — a nested list whose cells may be Complex, Integer or Float (reals go on the
        // real axis). Signatured, so it accepts the `rows=` keyword and shows up under inspect.
        m.fn("Matrix", {{"rows", "List"}}, "ComplexMatrix", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "Matrix");
            if (args.size() != 1) throw KiritoError("Matrix expects a nested list of rows");
            std::vector<std::vector<cdouble>> grid;
            for (Value row : args[0].items()) {
                if (!row.isList()) throw KiritoError("Matrix expects a nested list of rows");
                std::vector<cdouble> r;
                for (Value cell : row.items()) r.push_back(cpx::asComplex(vm, cell.handle(), "Matrix element"));
                grid.push_back(std::move(r));
            }
            std::size_t r = grid.size(), c = r ? grid[0].size() : 0;
            for (const auto& row : grid)
                if (row.size() != c) throw KiritoError("Matrix rows must have equal length");
            auto mtx = cpx::makeMatrix(r, c);
            for (std::size_t i = 0; i < r; ++i)
                for (std::size_t j = 0; j < c; ++j) mtx->at(i, j) = grid[i][j];
            return vm.alloc(std::move(mtx));
        });
        m.fn("zeros", {{"rows", "Integer"}, {"cols", "Integer"}}, "ComplexMatrix", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "zeros");
            const int64_t rows = args[0].asInt("zeros rows"), cols = args[1].asInt("zeros cols");
            if (rows < 0 || cols < 0) throw KiritoError("complex.zeros: dimensions must be non-negative");
            cpx::requireMatrixSize(static_cast<uint64_t>(rows), static_cast<uint64_t>(cols));
            return vm.alloc(cpx::makeMatrix(toSize(rows), toSize(cols)));
        });
        m.fn("ones", {{"rows", "Integer"}, {"cols", "Integer"}}, "ComplexMatrix", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            Args args(vm, a, "ones");
            const int64_t rows = args[0].asInt("ones rows"), cols = args[1].asInt("ones cols");
            if (rows < 0 || cols < 0) throw KiritoError("complex.ones: dimensions must be non-negative");
            cpx::requireMatrixSize(static_cast<uint64_t>(rows), static_cast<uint64_t>(cols));
            return vm.alloc(cpx::makeMatrix(toSize(rows), toSize(cols), cdouble(1.0, 0.0)));
        });
        m.fn("identity", {{"n", "Integer"}}, "ComplexMatrix", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            auto n64 = Args(vm, a, "identity")[0].asInt("identity n");
            if (n64 < 0) throw KiritoError("complex.identity: dimension must be non-negative");
            cpx::requireMatrixSize(static_cast<uint64_t>(n64), static_cast<uint64_t>(n64));
            const std::size_t n = toSize(n64);
            auto mtx = cpx::makeMatrix(n, n);
            for (std::size_t i = 0; i < n; ++i) mtx->at(i, i) = cdouble(1.0, 0.0);
            return vm.alloc(std::move(mtx));
        });
        // vector(list) -> a 1×n row-vector ComplexMatrix (cells may be Complex or numbers).
        m.fn("vector", {{"values", "List"}}, "ComplexMatrix", [](KiritoVM& vm, std::span<const Handle> a) -> Handle {
            std::vector<cdouble> xs;
            for (Value e : Args(vm, a, "vector")[0].items()) xs.push_back(cpx::asComplex(vm, e.handle(), "vector element"));
            std::size_t n = xs.size();
            return vm.alloc(cpx::fromTensor(tensor::Tensor<cdouble>(tensor::Shape{1, n}, std::move(xs))));
        });
    }
};

}  // namespace kirito

#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif
#endif
