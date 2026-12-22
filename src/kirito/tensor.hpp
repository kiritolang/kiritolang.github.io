#ifndef KIRITO_TENSOR_HPP
#define KIRITO_TENSOR_HPP

#include <algorithm>
#include <cmath>
#include <complex>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "tensor_kernels.hpp"

// A small, dependency-free N-dimensional tensor engine. It is intentionally separate from anything
// Kirito-specific (no VM, no handles) so it is reusable, unit-testable on its own, and so the real
// `matrix` / `complex` matrix types and the Kirito `tensor` module can all be built on top of one
// implementation of the core operations.
//
// Element type `T` is a template parameter, so the same engine serves Float (double), Complex
// (std::complex<double>) or any other arithmetic-like type. Storage is a single contiguous,
// row-major (C-order) buffer. That single-buffer design is deliberate: it is CPU-only today, but a
// future device backend can replace `data` with a GPU buffer and swap these element loops for
// kernels without changing the public shape/stride contract. This core engine is a plain numeric
// container — reverse-mode autograd lives one layer up, in the VM's TensorVal (stdlib_tensor.hpp).

namespace kirito::tensor {

using Shape = std::vector<std::size_t>;

// Errors are a distinct type so the Kirito module layer can translate them into KiritoError without
// the engine depending on Kirito's error type.
struct TensorError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// The range diagnostics of the engine and of the tensor, matrix and complex modules built on it: one wording each,
// naming the operation and the offending value next to the shape it does not fit.
// A shape as Kirito prints it (`[2, 3]`).
inline std::string shapeText(const Shape& s) {
    std::string text = "[";
    for (std::size_t i = 0; i < s.size(); ++i) text += (i ? ", " : "") + std::to_string(s[i]);
    return text + "]";
}
// "squeeze: axis 3 is out of range for a tensor of rank 2"; `axis` as the caller gave it: a Kirito Integer, negative
// or not, or the unsigned axis of the C++ API.
template <std::integral Axis>
std::string axisOutOfRange(std::string_view op, Axis axis, std::size_t rank) {
    return std::string(op) + ": axis " + std::to_string(axis) + " is out of range for a tensor of rank " +
           std::to_string(rank);
}
// "Tensor index 5 is out of range for axis 1 of shape [2, 3]"; `index` as the caller gave it: a Kirito Integer, or the
// unsigned position of the C++ API.
template <std::integral Index>
std::string indexOutOfRange(std::string_view what, Index index, std::size_t axis, const Shape& shape) {
    return std::string(what) + " index " + std::to_string(index) + " is out of range for axis " + std::to_string(axis) +
           " of shape " + shapeText(shape);
}
// "Matrix too large: 5000 x 5000 is more than 16777216 elements"
// The dimensions are 64-bit so that a request a 32-bit size_t cannot hold is named as the caller wrote it.
inline std::string matrixTooLarge(std::string_view type, std::uint64_t rows, std::uint64_t cols, std::uint64_t limit) {
    return std::string(type) + " too large: " + std::to_string(rows) + " x " + std::to_string(cols) + " is more than " +
           std::to_string(limit) + " elements";
}

// "Tensor too large: dimension 4294967296 is more than 67108864 elements": a shape dimension no tensor can hold, as given.
inline std::string dimensionTooLarge(std::uint64_t dimension, std::uint64_t limit) {
    return "Tensor too large: dimension " + std::to_string(dimension) + " is more than " + std::to_string(limit) +
           " elements";
}

// The Euclidean norm sqrt(sum |x|^2) of real or complex elements: Matrix.norm, ComplexMatrix.norm and tensor.norm.
// The squares are summed in order, as written, which keeps every ordinary result bit-for-bit what a plain loop gives.
// Only when that sum overflows to inf, or falls below the smallest normal Float (where squares lose digits or
// vanish), is the norm recomputed with every element divided by the largest magnitude first: the norm of
// [1e308, 1e308] is then 1.41e308, not inf, and that of [1e-310, 1e-310] 1.41e-310, not 0. `divided(x, f)` is x / f
// for a Float f, part by part for a complex x (spelled out: complex<double> / double need not be exactly that).
template <class Range, class Square, class Magnitude, class Divided>
double euclideanNorm(const Range& xs, Square square, Magnitude magnitude, Divided divided) {
    double sum = 0.0;
    for (const auto& x : xs) sum += square(x);
    if (!std::isinf(sum) && !(sum < std::numeric_limits<double>::min())) return std::sqrt(sum);   // NaN included
    double largest = 0.0;
    for (const auto& x : xs) largest = std::max(largest, magnitude(x));
    if (largest == 0.0 || std::isinf(largest)) return largest;
    double scaled = 0.0;
    for (const auto& x : xs) scaled += square(divided(x, largest));
    return largest * std::sqrt(scaled);
}

// z / w for complex numbers: the single complex division of Kirito (Complex `/`, complex powers, and every complex
// tensor, matrix and linear-algebra quotient), the same on every platform. It is Smith's method as libgcc's
// `__divdc3` arranges it, which it replaces because that gave NaN for finite operands ((1+2i) / (1e-308+0i) was
// nan+inf i), with two changes:
// - the numerator and the denominator are scaled by powers of two separately (Baudin and Smith, "A Robust Complex
//   Division in Scilab", 2012), so that scaling one up never overflows the other;
// - for a subnormal ratio, which has lost digits, x * small / big is formed as small * (x / big), except for a
//   zero `small` (a real or imaginary denominator: x * ratio is then exact) and where a finite x / big overflows.
// The quotient of finite operands is then within a few units in the last place, normwise, of the exact one, and
// bit for bit libgcc's wherever that had no NaN. A result with two NaN parts is recovered as C's Annex G does (a
// numerator over a zero denominator, or an infinite one over a finite denominator, is infinite; a finite numerator
// over an infinite denominator is zero). The callers that must refuse a zero denominator check first.
inline std::complex<double> complexQuotient(std::complex<double> z, std::complex<double> w) {
    using Limits = std::numeric_limits<double>;
    double a = z.real(), b = z.imag(), c = w.real(), d = w.imag();
    const double half = Limits::max() / 2.0, low = Limits::min() * 2.0 / Limits::epsilon();
    const double up = 2.0 / (Limits::epsilon() * Limits::epsilon());
    const double top = std::max(std::fabs(a), std::fabs(b)), bottom = std::max(std::fabs(c), std::fabs(d));
    double scale = 1.0;   // the quotient is the scaled one times `scale`; all powers of two
    if (top >= half) { a /= 2.0; b /= 2.0; scale *= 2.0; }
    if (bottom >= half) { c /= 2.0; d /= 2.0; scale /= 2.0; }
    if (top <= low) { a *= up; b *= up; scale /= up; }
    if (bottom <= low) { c *= up; d *= up; scale *= up; }
    const bool swap = std::fabs(c) < std::fabs(d);
    const double big = swap ? d : c, small = swap ? c : d;
    const double ratio = small / big, denominator = small * ratio + big;
    auto timesRatio = [&](double x) {
        if (std::fabs(ratio) > Limits::min() || small == 0.0) return x * ratio;
        const double share = x / big;
        return std::isinf(share) && std::isfinite(x) ? x * ratio : small * share;
    };
    const double re = (swap ? timesRatio(a) + b : timesRatio(b) + a) / denominator * scale;
    const double im = (swap ? timesRatio(b) - a : b - timesRatio(a)) / denominator * scale;
    if (!std::isnan(re) || !std::isnan(im)) return {re, im};
    a = z.real(); b = z.imag(); c = w.real(); d = w.imag();
    const double inf = Limits::infinity();
    if (c == 0.0 && d == 0.0 && (!std::isnan(a) || !std::isnan(b)))
        return {std::copysign(inf, c) * a, std::copysign(inf, c) * b};
    auto unit = [](double x) { return std::copysign(std::isinf(x) ? 1.0 : 0.0, x); };
    if ((std::isinf(a) || std::isinf(b)) && std::isfinite(c) && std::isfinite(d))
        return {inf * (unit(a) * c + unit(b) * d), inf * (unit(b) * c - unit(a) * d)};
    if ((std::isinf(c) || std::isinf(d)) && std::isfinite(a) && std::isfinite(b))
        return {0.0 * (a * unit(c) + b * unit(d)), 0.0 * (b * unit(c) - a * unit(d))};
    return {re, im};
}
// x / y for the engine's element types: through complexQuotient for a complex one.
template <class T>
T quotient(const T& x, const T& y) {
    if constexpr (std::is_same_v<T, std::complex<double>>) return complexQuotient(x, y);
    else return x / y;
}

inline std::size_t numel(const Shape& s) {
    std::size_t n = 1;
    for (std::size_t d : s) n *= d;
    return n;
}

// Element-count cap enforced at the single point every tensor allocates from a shape (the fill
// constructor below). It is the backstop for ops whose *result* dwarfs their inputs — outer / kron /
// matmul / tensordot / broadcastto / concatenate / stack — which build their output with this
// constructor and so previously could let `numel` overflow size_t or hit std::bad_alloc. Computing
// the product with the running division check throws a clean, catchable TensorError("Tensor too
// large") instead. The Kirito layer's tns::checkSize delegates here so the cap is single-sourced.
inline constexpr std::size_t kMaxElems = 64ull * 1024 * 1024;
// Maximum rank (number of dimensions). NumPy's ndim ceiling, and critically the guard that keeps a
// tensor's rank bounded so the RECURSIVE per-axis traversals (str/tolist/indexing) can't overflow the
// native stack. Enforced here — the single point every allocated shape passes through — so ops that
// build a high-rank shape from a valid one (reshape/expanddims/broadcastto) are covered too, not just
// the nested-list constructor.
inline constexpr std::size_t kMaxRank = 64;
inline std::size_t checkedNumel(const Shape& s) {
    if (s.size() > kMaxRank) throw TensorError("Tensor has too many dimensions (max 64)");
    std::size_t n = 1;
    bool empty = false;
    for (std::size_t d : s) {
        if (d == 0) { empty = true; continue; }   // the others still bound the loops over an empty tensor
        if (n > kMaxElems / d) throw TensorError("Tensor too large");
        n *= d;
    }
    return empty ? 0 : n;
}

// Row-major (C-order) strides for a shape: the step, in elements, to move one index along each axis.
inline Shape rowMajorStrides(const Shape& shape) {
    Shape st(shape.size());
    std::size_t acc = 1;
    for (std::size_t i = shape.size(); i-- > 0;) {
        st[i] = acc;
        acc *= shape[i];
    }
    return st;
}

// NumPy broadcasting: align shapes from the right; each axis must be equal or one of them 1.
inline Shape broadcastShapes(const Shape& a, const Shape& b) {
    std::size_t n = std::max(a.size(), b.size());
    Shape out(n);
    for (std::size_t i = 0; i < n; ++i) {
        std::size_t da = i + a.size() < n ? 1 : a[i + a.size() - n];
        std::size_t db = i + b.size() < n ? 1 : b[i + b.size() - n];
        // A size-1 axis broadcasts to the other extent — including 0: NumPy makes (1)·(0) -> 0, so a
        // zero-length axis wins (`std::max` would wrongly pick 1 and then index an empty buffer -> UB).
        if (da == db) out[i] = da;
        else if (da == 1) out[i] = db;
        else if (db == 1) out[i] = da;
        else throw TensorError("tensors are not broadcastable to a common shape");
    }
    return out;
}

template <class T>
class Tensor {
public:
    Shape shape;
    std::vector<T> data;  // contiguous, row-major (a future device backend would own this buffer)

    // No default constructor: a shape {} with no element would break the size invariant (at({}) would read past
    // the buffer). Say which tensor: Tensor<T>(Shape{}) is the scalar 0, Tensor<T>(Shape{0}) the empty one.
    Tensor() = delete;
    explicit Tensor(Shape s, T fill = T{}) : shape(std::move(s)), data(checkedNumel(shape), fill) {}
    Tensor(Shape s, std::vector<T> d) : shape(std::move(s)), data(std::move(d)) {
        // checkedNumel (not plain numel) so the data ctor enforces the rank/size caps too — this is
        // what makes reshape/flatten/expanddims/broadcastto (which route here) actually covered (A11-1).
        if (data.size() != checkedNumel(shape)) throw TensorError("tensor data size does not match its shape");
    }

    std::size_t ndim() const { return shape.size(); }
    std::size_t size() const { return data.size(); }
    Shape strides() const { return rowMajorStrides(shape); }
    bool isScalar() const { return shape.empty(); }

    std::size_t flatIndex(const Shape& idx) const {
        if (idx.size() != shape.size()) throw TensorError("wrong number of indices for this tensor");
        Shape st = strides();
        std::size_t off = 0;
        for (std::size_t i = 0; i < idx.size(); ++i) {
            if (idx[i] >= shape[i])
                throw TensorError(indexOutOfRange("Tensor", idx[i], i, shape));
            off += idx[i] * st[i];
        }
        return off;
    }
    T& at(const Shape& idx) { return data[flatIndex(idx)]; }
    T at(const Shape& idx) const { return data[flatIndex(idx)]; }
};

// ---- shape ops -------------------------------------------------------------------------------

template <class T>
Tensor<T> reshape(const Tensor<T>& t, const Shape& newshape) {
    if (numel(newshape) != t.size())
        throw TensorError("reshape: cannot reshape a tensor of shape " + shapeText(t.shape) + " (" + std::to_string(t.size()) +
                          " elements) to " + shapeText(newshape));
    return Tensor<T>(newshape, t.data);
}

template <class T>
Tensor<T> flatten(const Tensor<T>& t) {
    return Tensor<T>(Shape{t.size()}, t.data);
}

// Reorder axes. `axes` is a permutation of 0..ndim-1.
template <class T>
Tensor<T> permute(const Tensor<T>& t, const Shape& axes) {
    if (axes.size() != t.ndim()) throw TensorError("permute: axes count must equal the tensor rank");
    std::vector<bool> seen(t.ndim(), false);
    Shape newshape(t.ndim());
    for (std::size_t i = 0; i < axes.size(); ++i) {
        if (axes[i] >= t.ndim() || seen[axes[i]]) throw TensorError("permute: axes must be a permutation");
        seen[axes[i]] = true;
        newshape[i] = t.shape[axes[i]];
    }
    Tensor<T> out(newshape);
    Shape oldst = t.strides(), nst = out.strides();
    for (std::size_t lin = 0; lin < out.size(); ++lin) {
        std::size_t rem = lin, oldoff = 0;
        for (std::size_t i = 0; i < out.ndim(); ++i) {
            std::size_t coord = rem / nst[i];
            rem %= nst[i];
            oldoff += coord * oldst[axes[i]];
        }
        out.data[lin] = t.data[oldoff];
    }
    return out;
}

// Transpose = reverse every axis (the matrix transpose when the tensor is 2-D).
template <class T>
Tensor<T> transpose(const Tensor<T>& t) {
    Shape axes(t.ndim());
    for (std::size_t i = 0; i < t.ndim(); ++i) axes[i] = t.ndim() - 1 - i;
    return permute(t, axes);
}

// ---- elementwise -----------------------------------------------------------------------------

template <class T, class Fn>
Tensor<T> mapUnary(const Tensor<T>& t, Fn fn) {
    Tensor<T> out(t.shape);
    kernels::mapUnaryContig(t.data.data(), out.data.data(), t.size(), fn);
    return out;
}

// Binary elementwise with NumPy broadcasting.
template <class T, class Op>
Tensor<T> elementwise(const Tensor<T>& a, const Tensor<T>& b, Op op) {
    // Fast path: identical shapes need no broadcasting, so skip the per-element stride/coord math
    // (a divide+modulo per axis) and walk both contiguous row-major buffers directly. This is the
    // common case for add/sub/mul/div and the comparison masks. Same op, same element order → results
    // are bit-identical to the general path (NaN propagation and the div-by-zero throw included).
    if (a.shape == b.shape) {
        Tensor<T> out(a.shape);
        kernels::ewiseBinaryContig(a.data.data(), b.data.data(), out.data.data(), a.data.size(), op);
        return out;
    }
    Shape outshape = broadcastShapes(a.shape, b.shape);
    Tensor<T> out(outshape);
    Shape ost = out.strides(), ast = a.strides(), bst = b.strides();
    std::size_t apad = outshape.size() - a.ndim(), bpad = outshape.size() - b.ndim();
    for (std::size_t lin = 0; lin < out.size(); ++lin) {
        std::size_t rem = lin, aoff = 0, boff = 0;
        for (std::size_t i = 0; i < outshape.size(); ++i) {
            std::size_t coord = rem / ost[i];
            rem %= ost[i];
            if (i >= apad) { std::size_t ai = i - apad; aoff += (a.shape[ai] == 1 ? 0 : coord) * ast[ai]; }
            if (i >= bpad) { std::size_t bi = i - bpad; boff += (b.shape[bi] == 1 ? 0 : coord) * bst[bi]; }
        }
        out.data[lin] = op(a.data[aoff], b.data[boff]);
    }
    return out;
}

template <class T> Tensor<T> add(const Tensor<T>& a, const Tensor<T>& b) { return elementwise(a, b, [](T x, T y) { return x + y; }); }
template <class T> Tensor<T> sub(const Tensor<T>& a, const Tensor<T>& b) { return elementwise(a, b, [](T x, T y) { return x - y; }); }
template <class T> Tensor<T> mul(const Tensor<T>& a, const Tensor<T>& b) { return elementwise(a, b, [](T x, T y) { return x * y; }); }
template <class T> Tensor<T> div(const Tensor<T>& a, const Tensor<T>& b) {
    return elementwise(a, b, [](T x, T y) {
        if (y == T{}) throw TensorError("tensor division by zero");
        return quotient(x, y);
    });
}
template <class T> Tensor<T> scalarOp(const Tensor<T>& a, T s, char op) {
    // Checked up front, so an empty tensor refuses a bad operator too.
    if (op != '+' && op != '-' && op != '*' && op != '/')
        throw TensorError(std::string("scalarOp: unknown operator '") + op + "'");
    return mapUnary(a, [s, op](T x) -> T {
        switch (op) {
            case '+': { return x + s; } break;
            case '-': { return x - s; } break;
            case '*': { return x * s; } break;
            case '/': { if (s == T{}) throw TensorError("tensor division by zero"); return quotient(x, s); } break;
        }
        return x;
    });
}
template <class T> Tensor<T> negate(const Tensor<T>& a) { return mapUnary(a, [](T x) { return -x; }); }

// ---- matmul (2-D, and N-D batched over the leading dims) --------------------------------------

template <class T>
Tensor<T> matmul(const Tensor<T>& a, const Tensor<T>& b) {
    if (a.ndim() < 2 || b.ndim() < 2) throw TensorError("matmul requires tensors of rank >= 2");
    std::size_t m = a.shape[a.ndim() - 2], k = a.shape[a.ndim() - 1];
    std::size_t k2 = b.shape[b.ndim() - 2], n = b.shape[b.ndim() - 1];
    if (k != k2) throw TensorError("matmul: inner dimensions differ");
    Shape abatch(a.shape.begin(), a.shape.end() - 2), bbatch(b.shape.begin(), b.shape.end() - 2);
    Shape batch = broadcastShapes(abatch, bbatch);
    Shape outshape = batch;
    outshape.push_back(m);
    outshape.push_back(n);
    Tensor<T> out(outshape);
    std::size_t batchN = numel(batch);
    std::size_t aMat = m * k, bMat = k * n, oMat = m * n;
    Shape bst = rowMajorStrides(batch), ast = rowMajorStrides(abatch), bbst = rowMajorStrides(bbatch);
    for (std::size_t bi = 0; bi < batchN; ++bi) {
        // map the broadcast batch index back to each operand's batch offset
        std::size_t rem = bi, aBatchOff = 0, bBatchOff = 0;
        for (std::size_t i = 0; i < batch.size(); ++i) {
            std::size_t coord = rem / bst[i];
            rem %= bst[i];
            std::size_t apad = batch.size() - abatch.size(), bpad = batch.size() - bbatch.size();
            if (i >= apad) { std::size_t ai = i - apad; aBatchOff += (abatch[ai] == 1 ? 0 : coord) * ast[ai]; }
            if (i >= bpad) { std::size_t bj = i - bpad; bBatchOff += (bbatch[bj] == 1 ? 0 : coord) * bbst[bj]; }
        }
        const T* A = a.data.data() + aBatchOff * aMat;
        const T* B = b.data.data() + bBatchOff * bMat;
        T* O = out.data.data() + bi * oMat;
        kernels::matmulIKJ(A, B, O, m, k, n);
    }
    return out;
}

// Dot product of two 1-D tensors of equal length (a scalar).
template <class T>
T dot(const Tensor<T>& a, const Tensor<T>& b) {
    if (a.ndim() != 1 || b.ndim() != 1) throw TensorError("dot requires two 1-D tensors");
    if (a.size() != b.size()) throw TensorError("dot requires vectors of equal length");
    return kernels::dotContig(a.data.data(), b.data.data(), a.size());
}

// ---- reductions ------------------------------------------------------------------------------

template <class T> T sumAll(const Tensor<T>& t) {
    return kernels::reduceContig(t.data.data(), t.data.size(), [](T acc, T x) { return acc + x; }, T{});
}
template <class T> T prodAll(const Tensor<T>& t) {
    return kernels::reduceContig(t.data.data(), t.data.size(), [](T acc, T x) { return acc * x; }, T{1});
}

// max/min combiners that PROPAGATE NaN (numpy amax/amin semantics): if either operand is NaN the
// result is NaN. std::max/std::min and a bare `x < m` do NOT — `max(x, NaN)` keeps x but
// `max(NaN, x)` keeps NaN — so a reduction seeded by the first element gives a DIFFERENT answer for
// the same multiset depending on where the NaN sits (a03 A13-1). Integer T has no NaN: plain max/min.
template <class T> T nanpropMax(T a, T b) {
    if constexpr (std::is_floating_point_v<T>)
        if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<T>::quiet_NaN();
    return a < b ? b : a;
}
template <class T> T nanpropMin(T a, T b) {
    if constexpr (std::is_floating_point_v<T>)
        if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<T>::quiet_NaN();
    return b < a ? b : a;
}

template <class T> T minAll(const Tensor<T>& t) {
    if constexpr (std::is_arithmetic_v<T>) {
        if (t.data.empty()) throw TensorError("min of an empty tensor");
        // Seed the fold on the first element and fold the whole buffer (including it) — nanprop-safe.
        return kernels::reduceContig(t.data.data(), t.data.size(),
                                     [](T a, T b) { return nanpropMin(a, b); }, t.data[0]);
    } else {
        throw TensorError("min is not defined for this dtype (it is not ordered)");
    }
}
template <class T> T maxAll(const Tensor<T>& t) {
    if constexpr (std::is_arithmetic_v<T>) {
        if (t.data.empty()) throw TensorError("max of an empty tensor");
        return kernels::reduceContig(t.data.data(), t.data.size(),
                                     [](T a, T b) { return nanpropMax(a, b); }, t.data[0]);
    } else {
        throw TensorError("max is not defined for this dtype (it is not ordered)");
    }
}

// Reduce one axis with a combiner `comb(acc, x)`. Seeded with the first element along the axis, so an
// empty axis has nothing to seed and throws — EXCEPT when an `identity` is supplied (sum→0, prod→1),
// in which case the accumulator starts at the identity and an empty axis yields it (NumPy semantics).
template <class T, class Comb>
Tensor<T> reduceAxis(const Tensor<T>& t, std::size_t axis, Comb comb,
                     std::optional<std::type_identity_t<T>> identity = std::nullopt) {
    if (axis >= t.ndim()) throw TensorError(axisOutOfRange("reduceAxis", axis, t.ndim()));
    Shape outshape;
    for (std::size_t i = 0; i < t.ndim(); ++i) if (i != axis) outshape.push_back(t.shape[i]);
    Tensor<T> out(outshape);
    Shape st = t.strides();
    std::size_t axislen = t.shape[axis], axisstep = st[axis];
    if (axislen == 0 && out.size() > 0 && !identity)  // no first element to seed and no identity to fall back on
        throw TensorError("zero-size reduction: cannot reduce over an empty axis");
    Shape ost = out.strides();
    // For each output cell, walk the reduced axis in the source.
    for (std::size_t olin = 0; olin < out.size(); ++olin) {
        // unravel olin over outshape, then build the source base offset (axis index 0)
        std::size_t rem = olin, base = 0, oi = 0;
        for (std::size_t i = 0; i < t.ndim(); ++i) {
            if (i == axis) continue;
            std::size_t coord = ost.empty() ? 0 : rem / ost[oi];
            if (!ost.empty()) rem %= ost[oi];
            base += coord * st[i];
            ++oi;
        }
        const T* idptr = identity ? &*identity : nullptr;
        out.data[olin] = kernels::reduceStrided(t.data.data() + base, axislen, axisstep, comb, idptr);
    }
    return out;
}

// ---- 2-D linear algebra (square matrices) ----------------------------------------------------
// Pivot selection uses std::abs(T): a double for real, a magnitude for complex — so the same code
// is numerically sound for both. These back the `matrix` and `complex` matrix types.

template <class T>
T trace(const Tensor<T>& t) {
    if (t.ndim() != 2 || t.shape[0] != t.shape[1]) throw TensorError("trace requires a square 2-D tensor");
    std::size_t n = t.shape[0];
    T s = T{};
    for (std::size_t i = 0; i < n; ++i) s += t.data[i * n + i];
    return s;
}

// Largest element magnitude, used to scale the singularity threshold so that a well-conditioned but
// small-magnitude matrix (e.g. diag(1e-200), condition number 1) is not falsely declared singular by
// a fixed absolute tolerance. |·| is real for both real and complex T.
template <class T>
double maxAbsElem(const Tensor<T>& t) {
    double m = 0.0;
    for (const T& v : t.data) { double a = std::abs(v); if (a > m) m = a; }
    return m;
}

// How luFactor decides that a matrix is singular. `solve` and `inverse` need a usable factorization, so a pivot
// below kSingularTolerance × the largest element magnitude counts as zero (dividing by it would only amplify
// rounding noise). `determinant` is the product of the pivots, NumPy's rule: only an exactly zero pivot makes it 0.
enum class Singularity { Tolerant, ExactZeroOnly };
inline constexpr double kSingularTolerance = 1e-15;

// PA = LU by Gaussian elimination with partial pivoting, packed into one row-major n×n buffer (L's unit
// diagonal is implied). pivotRow[k] is the row swapped with row k at step k. When `singular`, elimination
// stopped at the first pivot that counts as zero under `rule`, and the rest is unspecified.
template <class T>
struct LU {
    std::size_t n = 0;
    std::vector<T> a;
    std::vector<std::size_t> pivotRow;
    bool singular = false;
};

// O(n^3). Precondition: `t` is a square 2-D tensor.
template <class T>
LU<T> luFactor(const Tensor<T>& t, Singularity rule = Singularity::Tolerant) {
    const std::size_t n = t.shape[0];
    LU<T> f{n, t.data, std::vector<std::size_t>(n), false};
    std::vector<T>& a = f.a;
    const double scale = maxAbsElem(t);
    // An infinite element makes the scale-relative tol infinite, so the first finite pivot would
    // satisfy `pmag < tol` and wrongly pass for singular before the non-finite pivot is ever reached. Reject
    // it up front (a NaN element is still caught later when it propagates into a pivot).
    if (!std::isfinite(scale)) throw TensorError("matrix contains a non-finite value (inf or NaN)");
    const double tol = rule == Singularity::ExactZeroOnly ? 0.0
                                                         : (scale > 0.0 ? scale : 1.0) * kSingularTolerance;
    for (std::size_t k = 0; k < n; ++k) {
        std::size_t piv = k;
        for (std::size_t i = k + 1; i < n; ++i)
            if (std::abs(a[i * n + k]) > std::abs(a[piv * n + k])) piv = i;
        const double pmag = std::abs(a[piv * n + k]);   // |pivot| is real for both real and complex T
        if (!std::isfinite(pmag)) throw TensorError("matrix contains a non-finite value (inf or NaN)");
        if (pmag < tol || pmag == 0.0) { f.singular = true; return f; }
        f.pivotRow[k] = piv;
        if (piv != k)
            for (std::size_t j = 0; j < n; ++j) std::swap(a[k * n + j], a[piv * n + j]);
        for (std::size_t i = k + 1; i < n; ++i) {
            const T m = a[i * n + k] = quotient(a[i * n + k], a[k * n + k]);
            for (std::size_t j = k + 1; j < n; ++j) a[i * n + j] = a[i * n + j] - m * a[k * n + j];
        }
    }
    return f;
}

// Solve A X = B from A's factors: permute, then substitute forward and back, O(n^2) per column of B.
// Precondition: !f.singular, and B is f.n×m.
template <class T>
Tensor<T> luSolve(const LU<T>& f, Tensor<T> b) {
    const std::size_t n = f.n, m = b.shape[1];
    for (std::size_t k = 0; k < n; ++k)
        if (f.pivotRow[k] != k)
            for (std::size_t c = 0; c < m; ++c) std::swap(b.data[k * m + c], b.data[f.pivotRow[k] * m + c]);
    auto subtractRow = [&](std::size_t i, std::size_t j) {   // row i -= coefficient(i, j) * row j
        const T x = f.a[i * n + j];
        for (std::size_t c = 0; c < m; ++c) b.data[i * m + c] = b.data[i * m + c] - x * b.data[j * m + c];
    };
    for (std::size_t i = 0; i < n; ++i)
        for (std::size_t j = 0; j < i; ++j) subtractRow(i, j);
    for (std::size_t i = n; i-- > 0;) {
        for (std::size_t j = i + 1; j < n; ++j) subtractRow(i, j);
        for (std::size_t c = 0; c < m; ++c) b.data[i * m + c] = quotient(b.data[i * m + c], f.a[i * n + i]);
    }
    return b;
}

template <class T>
T determinant(const Tensor<T>& t) {
    if (t.ndim() != 2 || t.shape[0] != t.shape[1]) throw TensorError("determinant requires a square 2-D tensor");
    // The running product is a Float: pivots of extreme magnitude can overflow it to inf or underflow it to 0.0,
    // as in NumPy (det(diag(1e200, 1e200)) is inf, det(diag(1e-200, 1e-200)) is 0.0).
    const LU<T> f = luFactor(t, Singularity::ExactZeroOnly);
    if (f.singular) return T{};
    T det = T{1};
    for (std::size_t k = 0; k < f.n; ++k) {
        if (f.pivotRow[k] != k) det = -det;
        det = det * f.a[k * f.n + k];
    }
    return det;
}

// The inverse solves A X = I — O(n^3), and singular exactly where `solve` and `determinant` say so.
template <class T>
Tensor<T> inverse(const Tensor<T>& t) {
    if (t.ndim() != 2 || t.shape[0] != t.shape[1]) throw TensorError("inverse requires a square 2-D tensor");
    const LU<T> f = luFactor(t);
    if (f.singular) throw TensorError("matrix is singular (no inverse)");
    Tensor<T> identity(t.shape);
    for (std::size_t i = 0; i < f.n; ++i) identity.data[i * f.n + i] = T{1};
    return luSolve(f, std::move(identity));
}

// ---- coordinate helpers ----------------------------------------------------------------------
// Unravel a flat (row-major) index into per-axis coordinates for `shape`.
inline Shape unravel(std::size_t lin, const Shape& shape) {
    Shape st = rowMajorStrides(shape), coord(shape.size());
    for (std::size_t i = 0; i < shape.size(); ++i) { coord[i] = lin / st[i]; lin %= st[i]; }
    return coord;
}

// ---- structural ops --------------------------------------------------------------------------

// The index sequence for a resolved slice. Count-driven (not `i += step`): a near-INT64_MAX step
// would signed-overflow that increment (UB) and fail to terminate. start/stop are clamped to the axis
// length by resolveSlice, so the span and element count can't overflow.
// The indices start, start + step, ... up to but excluding stop (step != 0; an empty list if stop is not ahead of
// start in the direction of step). The arithmetic is overflow-safe for any int64 bounds; more than kMaxElems indices
// throw "Tensor too large" rather than exhaust memory.
inline std::vector<std::int64_t> slicePicks(std::int64_t start, std::int64_t stop, std::int64_t step) {
    if (step == 0) throw TensorError("slice step cannot be zero");
    std::vector<std::int64_t> picks;
    if (step > 0 ? stop <= start : start <= stop) return picks;
    const uint64_t span = step > 0 ? static_cast<uint64_t>(stop) - static_cast<uint64_t>(start)
                                   : static_cast<uint64_t>(start) - static_cast<uint64_t>(stop);
    const uint64_t mag = step > 0 ? static_cast<uint64_t>(step) : 0ULL - static_cast<uint64_t>(step);   // |step|
    const uint64_t count = (span - 1) / mag + 1;
    if (count > kMaxElems) throw TensorError("Tensor too large");
    picks.reserve(static_cast<std::size_t>(count));
    // start + k * step stays between start and stop, so it fits int64; computed in unsigned arithmetic (wrapping)
    for (uint64_t k = 0; k < count; ++k)
        picks.push_back(static_cast<std::int64_t>(static_cast<uint64_t>(start) + k * static_cast<uint64_t>(step)));
    return picks;
}

// A single-axis strided slice. start/stop are resolved bounds, as Kirito's slicing produces them (clamped, never
// wrapped here): for a positive step 0 <= start, stop <= len; for a negative one -1 <= start, stop <= len - 1, where
// -1 is "before the first element". Other bounds throw. stop is exclusive in the walk direction; step != 0.
template <class T>
Tensor<T> sliceAxis(const Tensor<T>& t, std::size_t axis, std::int64_t start, std::int64_t stop, std::int64_t step) {
    if (axis >= t.ndim()) throw TensorError(axisOutOfRange("sliceAxis", axis, t.ndim()));
    if (step == 0) throw TensorError("slice step cannot be zero");
    const std::int64_t len = static_cast<std::int64_t>(t.shape[axis]);
    const std::int64_t lo = step > 0 ? 0 : -1, hi = step > 0 ? len : len - 1;
    if (start < lo || start > hi || stop < lo || stop > hi)
        throw TensorError("slice bounds out of range: start " + std::to_string(start) + ", stop " +
                          std::to_string(stop) + ", step " + std::to_string(step) + " on an axis of length " +
                          std::to_string(len));
    std::vector<std::int64_t> picks = slicePicks(start, stop, step);
    Shape outshape = t.shape;
    outshape[axis] = picks.size();
    Tensor<T> out(outshape);
    Shape ist = t.strides();
    // Advance an odometer coordinate over `outshape` (row-major, last axis fastest) instead of calling
    // unravel() per element — unravel heap-allocates two vectors on every call.
    Shape coord(t.ndim(), 0);
    for (std::size_t lin = 0; lin < out.size(); ++lin) {
        std::size_t off = 0;
        for (std::size_t d = 0; d < t.ndim(); ++d)
            off += (d == axis ? static_cast<std::size_t>(picks[coord[d]]) : coord[d]) * ist[d];
        out.data[lin] = t.data[off];
        for (std::size_t d = t.ndim(); d-- > 0;) { if (++coord[d] < outshape[d]) break; coord[d] = 0; }
    }
    return out;
}

// Reverse the order of elements along one axis.
template <class T>
Tensor<T> flip(const Tensor<T>& t, std::size_t axis) {
    if (axis >= t.ndim()) throw TensorError(axisOutOfRange("flip", axis, t.ndim()));
    return sliceAxis(t, axis, static_cast<std::ptrdiff_t>(t.shape[axis]) - 1, -1, -1);
}

// Join tensors along an existing axis; all must share shape off that axis.
template <class T>
Tensor<T> concatenate(const std::vector<const Tensor<T>*>& parts, std::size_t axis) {
    if (parts.empty()) throw TensorError("concatenate needs at least one tensor");
    std::size_t nd = parts[0]->ndim();
    if (axis >= nd) throw TensorError(axisOutOfRange("concatenate", axis, nd));
    Shape outshape = parts[0]->shape;
    std::size_t axisTotal = 0;
    for (const Tensor<T>* p : parts) {
        if (p->ndim() != nd) throw TensorError("concatenate: tensors must have the same rank");
        for (std::size_t d = 0; d < nd; ++d)
            if (d != axis && p->shape[d] != outshape[d]) throw TensorError("concatenate: shapes differ off the join axis");
        axisTotal += p->shape[axis];
    }
    outshape[axis] = axisTotal;
    Tensor<T> out(outshape);
    Shape ost = out.strides();
    std::size_t base = 0;  // running offset along `axis` in the output
    for (const Tensor<T>* p : parts) {
        Shape coord(nd, 0);   // odometer over p->shape (avoids a per-element unravel allocation)
        for (std::size_t lin = 0; lin < p->size(); ++lin) {
            std::size_t off = 0;
            for (std::size_t d = 0; d < nd; ++d) off += (d == axis ? coord[d] + base : coord[d]) * ost[d];
            out.data[off] = p->data[lin];
            for (std::size_t d = nd; d-- > 0;) { if (++coord[d] < p->shape[d]) break; coord[d] = 0; }
        }
        base += p->shape[axis];
    }
    return out;
}

// Gather rows along axis 0 by an index list (fancy indexing / np.take with axis 0).
template <class T>
Tensor<T> takeAxis0(const Tensor<T>& t, const std::vector<std::int64_t>& idx) {
    if (t.ndim() == 0) throw TensorError("cannot index a 0-D tensor");
    Shape outshape = t.shape;
    outshape[0] = idx.size();
    Tensor<T> out(outshape);
    std::size_t block = t.size() / (t.shape[0] == 0 ? 1 : t.shape[0]);
    std::int64_t dim = static_cast<std::int64_t>(t.shape[0]);
    for (std::size_t i = 0; i < idx.size(); ++i) {
        std::int64_t r = idx[i];
        if (r < 0) r += dim;   // NumPy-style: negatives count from the end, like scalar/slice indexing
        if (r < 0 || static_cast<std::uint64_t>(r) >= t.shape[0])
            throw TensorError(indexOutOfRange("Tensor", idx[i], 0, t.shape));
        std::copy(t.data.begin() + static_cast<std::ptrdiff_t>(r) * static_cast<std::ptrdiff_t>(block),
                  t.data.begin() + (static_cast<std::ptrdiff_t>(r) + 1) * static_cast<std::ptrdiff_t>(block),
                  out.data.begin() + static_cast<std::ptrdiff_t>(i) * static_cast<std::ptrdiff_t>(block));
    }
    return out;
}

// Cumulative scan along an axis with a binary op (cumsum/cumprod).
template <class T, class Op>
Tensor<T> cumulative(const Tensor<T>& t, std::size_t axis, Op op) {
    if (axis >= t.ndim()) throw TensorError(axisOutOfRange("cumulative", axis, t.ndim()));
    Tensor<T> out = t;
    Shape st = t.strides();
    std::size_t step = st[axis];
    Shape coord(t.ndim(), 0);   // odometer over t.shape (avoids a per-element unravel allocation)
    for (std::size_t lin = 0; lin < out.size(); ++lin) {
        if (coord[axis] != 0)   // first along the axis stays as-is
            out.data[lin] = op(out.data[lin - step], out.data[lin]);
        for (std::size_t d = t.ndim(); d-- > 0;) { if (++coord[d] < t.shape[d]) break; coord[d] = 0; }
    }
    return out;
}

// ---- linear algebra (extra) ------------------------------------------------------------------

// Solve A x = B for a square A (A: n×n, B: n×m or n).
template <class T>
Tensor<T> solve(const Tensor<T>& A, const Tensor<T>& B) {
    if (A.ndim() != 2 || A.shape[0] != A.shape[1]) throw TensorError("solve requires a square 2-D A");
    bool vec = B.ndim() == 1;
    Tensor<T> b2 = vec ? reshape(B, Shape{B.shape[0], 1}) : B;
    if (b2.ndim() != 2 || b2.shape[0] != A.shape[0]) throw TensorError("solve: A and B shapes are incompatible");
    const LU<T> f = luFactor(A);
    if (f.singular) throw TensorError("matrix is singular (no inverse)");
    Tensor<T> x = luSolve(f, std::move(b2));
    return vec ? reshape(x, Shape{x.shape[0]}) : x;
}

// Outer product of two 1-D tensors -> a 2-D tensor.
template <class T>
Tensor<T> outer(const Tensor<T>& a, const Tensor<T>& b) {
    if (a.ndim() != 1 || b.ndim() != 1) throw TensorError("outer requires two 1-D tensors");
    Tensor<T> out(Shape{a.size(), b.size()});
    for (std::size_t i = 0; i < a.size(); ++i)
        for (std::size_t j = 0; j < b.size(); ++j) out.data[i * b.size() + j] = a.data[i] * b.data[j];
    return out;
}

// Kronecker product of two 2-D tensors.
template <class T>
Tensor<T> kron(const Tensor<T>& a, const Tensor<T>& b) {
    if (a.ndim() != 2 || b.ndim() != 2) throw TensorError("kron requires two 2-D tensors");
    std::size_t ar = a.shape[0], ac = a.shape[1], br = b.shape[0], bc = b.shape[1];
    // Each extent is checked before it is multiplied: on a 32-bit size_t two zero-size inputs of 2**26 rows would
    // wrap to an empty {0, 0} result instead of being refused like any other shape past kMaxElems.
    const auto extent = [](std::size_t x, std::size_t y) {
        if (y != 0 && x > kMaxElems / y) throw TensorError("Tensor too large");
        return x * y;
    };
    Tensor<T> out(Shape{extent(ar, br), extent(ac, bc)});
    for (std::size_t i = 0; i < ar; ++i)
        for (std::size_t j = 0; j < ac; ++j)
            for (std::size_t k = 0; k < br; ++k)
                for (std::size_t l = 0; l < bc; ++l)
                    out.data[(i * br + k) * (ac * bc) + (j * bc + l)] = a.data[i * ac + j] * b.data[k * bc + l];
    return out;
}

}  // namespace kirito::tensor

#endif
