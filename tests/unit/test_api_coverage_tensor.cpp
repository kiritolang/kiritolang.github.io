// The tensor engine's public C++ surface (docs/pages/11-cpp-api.md, section 19), every function's failure paths and
// its results against an independent loop: construction and indexing, the shape operations, broadcasting with zero
// and size-1 axes, the elementwise and scalar operations, batched matmul with batch broadcasting, the products, the
// reductions with and without an identity, the linear algebra (pivoting, singular, 0x0, non-finite), and the
// structural operations. test_tensor.cpp checks the main path of each; this file checks what it leaves out.
// Why C++ and not a .ki golden: kirito::tensor is a C++ template library with no Kirito names; the Kirito tensor module
// above it validates its arguments before it calls in, so most of these preconditions cannot be reached from Kirito.
//
// Only the engine header is included, not kirito.hpp: the page says C++ code can include it alone (under the CMake
// build the shared precompiled header is included as well, so that claim is checked only when this file is compiled
// on its own, without it).
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

#include "../check.hpp"
#include "kirito/tensor.hpp"

namespace ts = kirito::tensor;
using ts::Shape;
using ts::Tensor;
using cd = std::complex<double>;

// A Tensor names its shape: there is no default constructor, whose shape {} with no element made at({}) read past
// the buffer.
static_assert(!std::is_default_constructible_v<Tensor<double>> && !std::is_default_constructible_v<Tensor<cd>>);

namespace {

Tensor<double> iota(Shape s, double from = 0.0) {
    Tensor<double> t(std::move(s));
    for (std::size_t i = 0; i < t.size(); ++i) t.data[i] = from + static_cast<double>(i);
    return t;
}

void constructionAndIndexing() {
    CHECK(ts::kMaxRank == 64 && ts::kMaxElems == 67108864u);
    const Tensor<double> filled(Shape{2, 3}, 7.5);
    CHECK(filled.size() == 6 && filled.ndim() == 2 && !filled.isScalar());
    for (double x : filled.data) CHECK(x == 7.5);
    const Tensor<double> zeros(Shape{4});
    CHECK(zeros.data == std::vector<double>(4, 0.0));
    const Tensor<double> scalar(Shape{}, 3.0);
    CHECK(scalar.isScalar() && scalar.size() == 1 && scalar.at({}) == 3.0 && scalar.strides().empty());
    const Tensor<double> empty(Shape{0, 3});
    CHECK(empty.size() == 0 && empty.ndim() == 2 && (empty.strides() == Shape{3, 1}));
    CHECK((iota({2, 3, 4}).strides() == Shape{12, 4, 1}) && (iota({5}).strides() == Shape{1}));
    CHECK(ts::numel({}) == 1 && ts::numel({0, 7}) == 0 && ts::numel({3, 5}) == 15);
    // Both constructors hold a shape to the rank and size caps.
    CHECK_THROWS_MSG(Tensor<double>(Shape(65, 1)), "Tensor has too many dimensions (max 64)");
    CHECK_THROWS_MSG(Tensor<double>(Shape(65, 1), std::vector<double>{1.0}), "Tensor has too many dimensions (max 64)");
    CHECK_THROWS_MSG(Tensor<double>(Shape{ts::kMaxElems + 1}), "Tensor too large");
    CHECK_THROWS_MSG(Tensor<double>(Shape{2, 2}, std::vector<double>{1, 2, 3, 4, 5}),
                     "tensor data size does not match its shape");
    CHECK_THROWS_MSG(Tensor<double>(Shape{}, std::vector<double>{}), "tensor data size does not match its shape");
    CHECK(Tensor<double>(Shape(64, 1), std::vector<double>{9.0}).size() == 1);
    // at(): every element by its row-major offset; a wrong index count or one index at its extent throws, also const.
    Tensor<double> t = iota({2, 3, 4});
    for (std::size_t i = 0; i < 2; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t k = 0; k < 4; ++k) CHECK(t.at({i, j, k}) == static_cast<double>(i * 12 + j * 4 + k));
    t.at({1, 2, 3}) = -1.0;
    CHECK(t.data[23] == -1.0);
    const Tensor<double>& ct = t;
    CHECK_THROWS_MSG(ct.at({1, 2}), "wrong number of indices for this tensor");
    CHECK_THROWS_MSG(t.at({1, 2, 3, 0}), "wrong number of indices for this tensor");
    CHECK_THROWS_MSG(ct.at({2, 0, 0}), "Tensor index 2 is out of range for axis 0 of shape [2, 3, 4]");
    CHECK_THROWS_MSG(t.at({0, 3, 0}), "Tensor index 3 is out of range for axis 1 of shape [2, 3, 4]");
    CHECK_THROWS_MSG(t.at({0, 0, 4}), "Tensor index 4 is out of range for axis 2 of shape [2, 3, 4]");
    CHECK_THROWS_MSG(t.at({0, 0, SIZE_MAX}), ("Tensor index " + std::to_string(SIZE_MAX) + " is out of range for axis 2").c_str());
    CHECK_THROWS_MSG(empty.at({0, 0}), "Tensor index 0 is out of range for axis 0 of shape [0, 3]");
    // The engine's errors are one catchable type, a std::runtime_error.
    bool caught = false;
    try { ts::reshape(t, {5}); } catch (const std::runtime_error& e) { caught = dynamic_cast<const ts::TensorError*>(&e) != nullptr; }
    CHECK(caught);
}

void shapeOperations() {
    const Tensor<double> t = iota({2, 3, 4});
    CHECK_THROWS_MSG(ts::reshape(t, {5, 5}), "reshape: cannot reshape a tensor of shape [2, 3, 4] (24 elements) to [5, 5]");
    CHECK_THROWS_MSG(ts::reshape(t, {}), "reshape: cannot reshape a tensor of shape [2, 3, 4] (24 elements) to []");
    const Tensor<double> r = ts::reshape(t, {4, 6});
    CHECK((r.shape == Shape{4, 6}) && r.data == t.data);
    CHECK(ts::reshape(Tensor<double>(Shape{1}, 5.0), {}).isScalar());
    CHECK((ts::reshape(Tensor<double>(Shape{0}), {0, 5}).shape == Shape{0, 5}));
    CHECK((ts::flatten(Tensor<double>(Shape{}, 2.0)).shape == Shape{1}));
    CHECK((ts::flatten(t).shape == Shape{24}) && ts::flatten(t).data == t.data);
    // permute: each output element against the source element its axes name.
    CHECK_THROWS_MSG(ts::permute(t, {0, 1}), "permute: axes count must equal the tensor rank");
    CHECK_THROWS_MSG(ts::permute(t, {0, 1, 3}), "permute: axes must be a permutation");
    CHECK_THROWS_MSG(ts::permute(t, {2, 2, 0}), "permute: axes must be a permutation");
    const Tensor<double> p = ts::permute(t, {2, 0, 1});
    CHECK((p.shape == Shape{4, 2, 3}));
    for (std::size_t a = 0; a < 4; ++a)
        for (std::size_t b = 0; b < 2; ++b)
            for (std::size_t c = 0; c < 3; ++c) CHECK(p.at({a, b, c}) == t.at({b, c, a}));
    // transpose reverses every axis: the 3-D one too; a 1-D or 0-D tensor is unchanged.
    const Tensor<double> tt = ts::transpose(t);
    CHECK((tt.shape == Shape{4, 3, 2}));
    for (std::size_t a = 0; a < 4; ++a)
        for (std::size_t b = 0; b < 3; ++b)
            for (std::size_t c = 0; c < 2; ++c) CHECK(tt.at({a, b, c}) == t.at({c, b, a}));
    CHECK(ts::transpose(iota({5})).data == iota({5}).data && ts::transpose(Tensor<double>(Shape{}, 1.0)).isScalar());
    CHECK((ts::transpose(Tensor<double>(Shape{0, 3})).shape == Shape{3, 0}));
    // broadcastShapes: right-aligned; equal, or one side 1; a size-1 axis meets 0 as 0.
    CHECK((ts::broadcastShapes({1}, {0}) == Shape{0}) && (ts::broadcastShapes({0}, {1}) == Shape{0}));
    CHECK((ts::broadcastShapes({}, {2, 3}) == Shape{2, 3}) && (ts::broadcastShapes({}, {}) == Shape{}));
    CHECK((ts::broadcastShapes({3, 1, 5}, {4, 1}) == Shape{3, 4, 5}));
    CHECK_THROWS_MSG(ts::broadcastShapes({2, 0}, {3, 0}), "tensors are not broadcastable to a common shape");
    CHECK_THROWS_MSG(ts::broadcastShapes({0}, {2}), "tensors are not broadcastable to a common shape");
    // unravel round-trips with the strides for a shape with a 1 in it.
    const Shape s{3, 1, 2};
    for (std::size_t lin = 0; lin < 6; ++lin) {
        const Shape c = ts::unravel(lin, s);
        CHECK(c[0] * 2 + c[1] * 2 + c[2] == lin && c[1] == 0);
    }
}

void elementwiseAndScalar() {
    // sub / mul / div with broadcasting ({2, 1} against {3}) against a loop over the broadcast coordinates.
    const Tensor<double> col(Shape{2, 1}, std::vector<double>{10, -4});
    const Tensor<double> row(Shape{3}, std::vector<double>{1, 2, 0.5});
    const Tensor<double> d = ts::sub(col, row), m = ts::mul(col, row), q = ts::div(col, row), a = ts::add(row, col);
    CHECK((d.shape == Shape{2, 3}) && (m.shape == Shape{2, 3}) && (q.shape == Shape{2, 3}) && (a.shape == Shape{2, 3}));
    for (std::size_t i = 0; i < 2; ++i)
        for (std::size_t j = 0; j < 3; ++j) {
            const double x = col.data[i], y = row.data[j];
            CHECK(d.at({i, j}) == x - y && m.at({i, j}) == x * y && q.at({i, j}) == x / y && a.at({i, j}) == y + x);
        }
    // A zero divisor anywhere throws, through the broadcasting path and the same-shape one, and for complex.
    CHECK_THROWS_MSG(ts::div(col, Tensor<double>(Shape{3}, std::vector<double>{1, 0, 1})), "tensor division by zero");
    CHECK_THROWS_MSG(ts::div(row, Tensor<double>(Shape{3}, std::vector<double>{1, 1, -0.0})), "tensor division by zero");
    CHECK_THROWS_MSG(ts::div(Tensor<cd>(Shape{1}, cd(1, 1)), Tensor<cd>(Shape{1}, cd(0, 0))), "tensor division by zero");
    CHECK(ts::div(Tensor<cd>(Shape{1}, cd(1, 1)), Tensor<cd>(Shape{1}, cd(0, 2))).data[0] == cd(0.5, -0.5));
    CHECK_THROWS_MSG(ts::add(iota({2, 3}), iota({2})), "tensors are not broadcastable to a common shape");
    // NaN and the infinities pass through as IEEE 754 says.
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    const Tensor<double> odd(Shape{3}, std::vector<double>{inf, nan, -0.0});
    const Tensor<double> s = ts::add(odd, Tensor<double>(Shape{3}, std::vector<double>{-inf, 1, 0.0}));
    CHECK(std::isnan(s.data[0]) && std::isnan(s.data[1]) && s.data[2] == 0.0 && !std::signbit(s.data[2]));
    // Zero-size broadcasting makes an empty result and calls nothing.
    CHECK((ts::elementwise(Tensor<double>(Shape{1, 0}), Tensor<double>(Shape{3, 1}), [](double, double) -> double {
               throw ts::TensorError("called");
           }).shape == Shape{3, 0}));
    // scalarOp: each of the four operators; a zero scalar divisor throws; the complex form.
    const Tensor<double> v(Shape{3}, std::vector<double>{1.5, -2, 8});
    CHECK((ts::scalarOp(v, 2.0, '+').data == std::vector<double>{3.5, 0, 10}));
    CHECK((ts::scalarOp(v, 2.0, '-').data == std::vector<double>{-0.5, -4, 6}));
    CHECK((ts::scalarOp(v, 2.0, '*').data == std::vector<double>{3, -4, 16}));
    CHECK((ts::scalarOp(v, 2.0, '/').data == std::vector<double>{0.75, -1, 4}));
    CHECK_THROWS_MSG(ts::scalarOp(v, 0.0, '/'), "tensor division by zero");
    CHECK_THROWS_MSG(ts::scalarOp(Tensor<cd>(Shape{1}), cd(0, 0), '/'), "tensor division by zero");
    CHECK(ts::scalarOp(Tensor<cd>(Shape{1}, cd(1, 2)), cd(0, 1), '*').data[0] == cd(-2, 1));
    CHECK(ts::scalarOp(Tensor<double>(Shape{0}), 0.0, '/').size() == 0);   // nothing divided, nothing thrown
    // Only the four operators: any other throws, also on an empty tensor and for complex.
    for (char op : {'%', '^', 'x', '\0', '='})
        CHECK_THROWS_MSG(ts::scalarOp(v, 2.0, op), (std::string("scalarOp: unknown operator '") + op + "'").c_str());
    CHECK_THROWS_MSG(ts::scalarOp(Tensor<double>(Shape{0}), 1.0, '%'), "scalarOp: unknown operator '%'");
    CHECK_THROWS_MSG(ts::scalarOp(Tensor<cd>(Shape{1}), cd(1, 0), '^'), "scalarOp: unknown operator '^'");
    CHECK((ts::negate(Tensor<double>(Shape{2}, std::vector<double>{0.0, -3})).data == std::vector<double>{-0.0, 3}));
    CHECK(std::signbit(ts::negate(Tensor<double>(Shape{1}, 0.0)).data[0]));
}

// The product of a[...batch..., m, k] and b[...batch..., k, n] at one broadcast batch coordinate, as a plain loop.
double matmulOracle(const Tensor<double>& a, const Tensor<double>& b, const Shape& outIdx) {
    const std::size_t nb = outIdx.size() - 2, k = a.shape[a.ndim() - 1];
    double sum = 0.0;
    for (std::size_t s = 0; s < k; ++s) {
        Shape ai(a.ndim()), bi(b.ndim());
        for (std::size_t d = 0; d < a.ndim() - 2; ++d) {
            const std::size_t od = nb - (a.ndim() - 2) + d;
            ai[d] = a.shape[d] == 1 ? 0 : outIdx[od];
        }
        for (std::size_t d = 0; d < b.ndim() - 2; ++d) {
            const std::size_t od = nb - (b.ndim() - 2) + d;
            bi[d] = b.shape[d] == 1 ? 0 : outIdx[od];
        }
        ai[a.ndim() - 2] = outIdx[nb];
        ai[a.ndim() - 1] = s;
        bi[b.ndim() - 2] = s;
        bi[b.ndim() - 1] = outIdx[nb + 1];
        sum += a.at(ai) * b.at(bi);
    }
    return sum;
}

void products() {
    CHECK_THROWS_MSG(ts::matmul(iota({3}), iota({3, 2})), "matmul requires tensors of rank >= 2");
    CHECK_THROWS_MSG(ts::matmul(iota({2, 3}), Tensor<double>(Shape{}, 1.0)), "matmul requires tensors of rank >= 2");
    CHECK_THROWS_MSG(ts::matmul(iota({2, 2, 3}), iota({3, 3, 2})), "tensors are not broadcastable to a common shape");
    // Batched with a broadcast batch: {2,1,2,3} x {3,3,2} -> {2,3,2,2}; and a rank-2 operand against a batch.
    const Tensor<double> a = iota({2, 1, 2, 3}, -5.0), b = iota({3, 3, 2}, 1.0), c = iota({3, 2}, 0.5);
    for (auto [lhs, rhs, want] : {std::tuple{&a, &b, Shape{2, 3, 2, 2}}, std::tuple{&a, &c, Shape{2, 1, 2, 2}},
                                  std::tuple{&c, &b, Shape{3, 3, 2}}}) {
        if (lhs == &c) {   // {3,2} x {3,3,2}: inner 2 vs 3 differ
            CHECK_THROWS_MSG(ts::matmul(*lhs, *rhs), "matmul: inner dimensions differ");
            continue;
        }
        const Tensor<double> o = ts::matmul(*lhs, *rhs);
        CHECK(o.shape == want);
        for (std::size_t lin = 0; lin < o.size(); ++lin) CHECK(o.data[lin] == matmulOracle(*lhs, *rhs, ts::unravel(lin, o.shape)));
    }
    // A zero inner dimension gives zeros; a zero outer one an empty result.
    CHECK(ts::matmul(Tensor<double>(Shape{2, 0}), Tensor<double>(Shape{0, 3})).data == std::vector<double>(6, 0.0));
    CHECK((ts::matmul(Tensor<double>(Shape{0, 4}), iota({4, 3})).shape == Shape{0, 3}));
    // dot / outer / kron: rank and length checks, and values against their definitions.
    CHECK_THROWS_MSG(ts::dot(iota({2, 2}), iota({4})), "dot requires two 1-D tensors");
    CHECK_THROWS_MSG(ts::dot(iota({3}), iota({4})), "dot requires vectors of equal length");
    CHECK(ts::dot(Tensor<double>(Shape{0}), Tensor<double>(Shape{0})) == 0.0);
    CHECK(ts::dot(Tensor<cd>(Shape{1}, cd(0, 1)), Tensor<cd>(Shape{1}, cd(0, 1))) == cd(-1, 0));   // no conjugation
    CHECK_THROWS_MSG(ts::outer(iota({2, 1}), iota({2})), "outer requires two 1-D tensors");
    const Tensor<double> u(Shape{3}, std::vector<double>{1, -2, 3}), w(Shape{2}, std::vector<double>{4, 0.5});
    const Tensor<double> uw = ts::outer(u, w);
    CHECK((uw.shape == Shape{3, 2}));
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 2; ++j) CHECK(uw.at({i, j}) == u.data[i] * w.data[j]);
    CHECK((ts::outer(Tensor<double>(Shape{0}), u).shape == Shape{0, 3}));
    CHECK_THROWS_MSG(ts::kron(iota({4}), iota({2, 2})), "kron requires two 2-D tensors");
    const Tensor<double> ka = iota({2, 3}, 1.0), kb = iota({3, 2}, -2.0);
    const Tensor<double> k = ts::kron(ka, kb);
    CHECK((k.shape == Shape{6, 6}));
    for (std::size_t i = 0; i < 2; ++i)
        for (std::size_t j = 0; j < 3; ++j)
            for (std::size_t r = 0; r < 3; ++r)
                for (std::size_t s = 0; s < 2; ++s) CHECK(k.at({i * 3 + r, j * 2 + s}) == ka.at({i, j}) * kb.at({r, s}));
}

// A kron whose result shape does not fit a size_t throws `Tensor too large`; it used to multiply the extents
// unchecked, which on a 32-bit build wrapped {2**26, 0} x {2**26, 0} to an empty {0, 0} result instead.
void kronOfHugeEmptyTensorsIsTooLarge() {
    const Tensor<double> tall(Shape{std::size_t{1} << 26, 0});
    CHECK_THROWS_MSG(ts::kron(tall, tall), "Tensor too large");
    const Tensor<double> wide(Shape{0, std::size_t{1} << 26});
    CHECK_THROWS_MSG(ts::kron(wide, wide), "Tensor too large");
    CHECK((ts::kron(tall, Tensor<double>(Shape{1, 3})).shape == Shape{std::size_t{1} << 26, 0}));
}

void reductions() {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(ts::sumAll(Tensor<double>(Shape{0})) == 0.0 && ts::sumAll(Tensor<cd>(Shape{2}, cd(1, -1))) == cd(2, -2));
    CHECK_THROWS_MSG(ts::minAll(Tensor<double>(Shape{0})), "min of an empty tensor");
    CHECK_THROWS_MSG(ts::maxAll(Tensor<double>(Shape{0, 4})), "max of an empty tensor");
    CHECK_THROWS_MSG(ts::maxAll(Tensor<cd>(Shape{1})), "max is not defined for this dtype (it is not ordered)");
    // A NaN anywhere wins, at the first, a middle and the last position.
    for (std::size_t at = 0; at < 3; ++at) {
        Tensor<double> t(Shape{3}, std::vector<double>{2, -7, 5});
        t.data[at] = nan;
        CHECK(std::isnan(ts::minAll(t)) && std::isnan(ts::maxAll(t)));
    }
    CHECK(ts::minAll(Tensor<double>(Shape{3}, std::vector<double>{2, -7, 5})) == -7.0);
    CHECK(ts::maxAll(Tensor<double>(Shape{1}, -0.5)) == -0.5);
    // reduceAxis on each axis of a 3-D tensor against a loop.
    const Tensor<double> t = iota({2, 3, 4}, 1.0);
    const auto plus = [](double x, double y) { return x + y; };
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const Tensor<double> r = ts::reduceAxis(t, axis, plus);
        Shape want;
        for (std::size_t d = 0; d < 3; ++d) if (d != axis) want.push_back(t.shape[d]);
        CHECK(r.shape == want);
        for (std::size_t lin = 0; lin < r.size(); ++lin) {
            const Shape o = ts::unravel(lin, r.shape);
            double sum = 0.0;
            for (std::size_t i = 0; i < t.shape[axis]; ++i) {
                Shape src;
                for (std::size_t d = 0, oi = 0; d < 3; ++d) src.push_back(d == axis ? i : o[oi++]);
                sum += t.at(src);
            }
            CHECK(r.data[lin] == sum);
        }
    }
    CHECK_THROWS_MSG(ts::reduceAxis(t, 3, plus), "reduceAxis: axis 3 is out of range for a tensor of rank 3");
    CHECK_THROWS_MSG(ts::reduceAxis(Tensor<double>(Shape{}, 1.0), 0, plus), "reduceAxis: axis 0 is out of range for a tensor of rank 0");
    // An empty axis: no element to seed with, so it throws unless an identity is given, which is then the result.
    const Tensor<double> hollow(Shape{3, 0});
    CHECK_THROWS_MSG(ts::reduceAxis(hollow, 1, plus), "zero-size reduction: cannot reduce over an empty axis");
    CHECK((ts::reduceAxis(hollow, 1, plus, 0.0).data == std::vector<double>(3, 0.0)));
    CHECK((ts::reduceAxis(hollow, 1, [](double x, double y) { return x * y; }, 1.0).data == std::vector<double>(3, 1.0)));
    CHECK((ts::reduceAxis(hollow, 0, plus).shape == Shape{0}));   // nothing to produce: no seed needed
    // The identity seeds a non-empty axis too (it is the first operand of the fold).
    CHECK((ts::reduceAxis(Tensor<double>(Shape{1, 2}, std::vector<double>{3, 4}), 1, plus, 100.0).data ==
           std::vector<double>{107}));
    // cumulative along each axis of a 2-D tensor, with a product.
    const Tensor<double> m = iota({3, 4}, 1.0);
    const auto times = [](double x, double y) { return x * y; };
    const Tensor<double> c0 = ts::cumulative(m, 0, times), c1 = ts::cumulative(m, 1, times);
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 4; ++j) {
            double down = 1.0, across = 1.0;
            for (std::size_t r = 0; r <= i; ++r) down *= m.at({r, j});
            for (std::size_t s = 0; s <= j; ++s) across *= m.at({i, s});
            CHECK(c0.at({i, j}) == down && c1.at({i, j}) == across);
        }
    CHECK_THROWS_MSG(ts::cumulative(m, 2, times), "cumulative: axis 2 is out of range for a tensor of rank 2");
    CHECK(ts::cumulative(Tensor<double>(Shape{0, 2}), 1, times).size() == 0);
}

void linearAlgebra() {
    const Tensor<double> notSquare = iota({2, 3});
    CHECK_THROWS_MSG(ts::trace(notSquare), "trace requires a square 2-D tensor");
    CHECK_THROWS_MSG(ts::trace(iota({4})), "trace requires a square 2-D tensor");
    CHECK(ts::trace(Tensor<double>(Shape{1, 1}, -2.5)) == -2.5 && ts::trace(Tensor<double>(Shape{0, 0})) == 0.0);
    CHECK(ts::trace(Tensor<cd>(Shape{2, 2}, std::vector<cd>{{1, 1}, {9, 9}, {9, 9}, {2, -3}})) == cd(3, -2));
    CHECK_THROWS_MSG(ts::determinant(iota({3})), "determinant requires a square 2-D tensor");
    CHECK_THROWS_MSG(ts::inverse(notSquare), "inverse requires a square 2-D tensor");
    CHECK_THROWS_MSG(ts::inverse(iota({2, 2, 2})), "inverse requires a square 2-D tensor");
    // determinant: a row swap flips the sign; a singular matrix gives 0; the empty matrix 1; a known 3x3.
    CHECK(ts::determinant(Tensor<double>(Shape{2, 2}, std::vector<double>{0, 1, 1, 0})) == -1.0);
    CHECK(ts::determinant(Tensor<double>(Shape{3, 3}, std::vector<double>{1, 2, 3, 2, 4, 6, 1, 0, 1})) == 0.0);
    CHECK(ts::determinant(Tensor<double>(Shape{0, 0})) == 1.0);
    const Tensor<double> m3(Shape{3, 3}, std::vector<double>{2, -3, 1, 2, 0, -1, 1, 4, 5});   // det = 49
    CHECK(std::fabs(ts::determinant(m3) - 49.0) < 1e-12);
    CHECK_THROWS_MSG(ts::determinant(Tensor<double>(Shape{2, 2}, std::vector<double>{1, 0, 0, INFINITY})), "non-finite");
    // A tiny but well-conditioned matrix is not singular (the threshold is relative to the largest element).
    const double tiny = 1e-150;
    CHECK(ts::determinant(Tensor<double>(Shape{2, 2}, std::vector<double>{tiny, 0, 0, tiny})) == tiny * tiny);
    CHECK(!ts::luFactor(Tensor<double>(Shape{2, 2}, std::vector<double>{1e-300, 0, 0, 1e-300})).singular);
    // inverse: A * inverse(A) is the identity for a 3x3 that needs pivoting; the 0x0 inverse is 0x0.
    const Tensor<double> inv = ts::inverse(m3), id = ts::matmul(m3, inv);
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 3; ++j) CHECK(std::fabs(id.at({i, j}) - (i == j ? 1.0 : 0.0)) < 1e-12);
    CHECK((ts::inverse(Tensor<double>(Shape{0, 0})).shape == Shape{0, 0}));
    CHECK_THROWS_MSG(ts::inverse(Tensor<double>(Shape{2, 2})), "matrix is singular (no inverse)");
    // solve: its shape checks, a 1-D right-hand side comes back 1-D, several columns at once, singular, non-finite.
    CHECK_THROWS_MSG(ts::solve(notSquare, iota({2})), "solve requires a square 2-D A");
    CHECK_THROWS_MSG(ts::solve(m3, iota({2})), "solve: A and B shapes are incompatible");
    CHECK_THROWS_MSG(ts::solve(m3, iota({2, 1})), "solve: A and B shapes are incompatible");
    CHECK_THROWS_MSG(ts::solve(m3, iota({3, 1, 1})), "solve: A and B shapes are incompatible");
    CHECK_THROWS_MSG(ts::solve(m3, Tensor<double>(Shape{}, 1.0)), "solve: A and B shapes are incompatible");
    CHECK_THROWS_MSG(ts::solve(Tensor<double>(Shape{2, 2}, std::vector<double>{1, 2, 2, 4}), iota({2})),
                     "matrix is singular (no inverse)");
    CHECK_THROWS_MSG(ts::solve(Tensor<double>(Shape{1, 1}, std::numeric_limits<double>::quiet_NaN()), iota({1})),
                     "non-finite");
    const Tensor<double> rhs1(Shape{3}, std::vector<double>{1, -2, 7});
    const Tensor<double> x1 = ts::solve(m3, rhs1);
    CHECK((x1.shape == Shape{3}));
    for (std::size_t i = 0; i < 3; ++i) {
        double row = 0.0;
        for (std::size_t j = 0; j < 3; ++j) row += m3.at({i, j}) * x1.data[j];
        CHECK(std::fabs(row - rhs1.data[i]) < 1e-12);
    }
    const Tensor<double> rhs2 = iota({3, 4}, -3.0), x2 = ts::solve(m3, rhs2), back = ts::matmul(m3, x2);
    CHECK((x2.shape == Shape{3, 4}));
    for (std::size_t i = 0; i < 12; ++i) CHECK(std::fabs(back.data[i] - rhs2.data[i]) < 1e-12);
    CHECK((ts::solve(m3, Tensor<double>(Shape{3, 0})).shape == Shape{3, 0}));
    // Seeded random systems: solve agrees with inverse(A) * b.
    std::mt19937_64 rng(20261222);
    std::uniform_real_distribution<double> u(-10.0, 10.0);
    for (int trial = 0; trial < 50; ++trial) {
        const std::size_t n = 1 + static_cast<std::size_t>(trial % 6);
        Tensor<double> A(Shape{n, n}), B(Shape{n, 2});
        for (double& x : A.data) x = u(rng);
        for (double& x : B.data) x = u(rng);
        for (std::size_t i = 0; i < n; ++i) A.data[i * n + i] += 40.0;   // diagonally dominant: well-conditioned
        const Tensor<double> X = ts::solve(A, B), Y = ts::matmul(ts::inverse(A), B);
        for (std::size_t i = 0; i < X.size(); ++i) CHECK(std::fabs(X.data[i] - Y.data[i]) < 1e-9);
    }
}

void structuralOperations() {
    const Tensor<double> m = iota({3, 4});
    CHECK_THROWS_MSG(ts::flip(m, 2), "flip: axis 2 is out of range for a tensor of rank 2");
    CHECK_THROWS_MSG(ts::flip(Tensor<double>(Shape{}, 1.0), 0), "flip: axis 0 is out of range for a tensor of rank 0");
    const Tensor<double> f = ts::flip(m, 1);
    for (std::size_t i = 0; i < 3; ++i)
        for (std::size_t j = 0; j < 4; ++j) CHECK(f.at({i, j}) == m.at({i, 3 - j}));
    // sliceAxis on the second axis, step 2 and step -3.
    const Tensor<double> s = ts::sliceAxis(m, 1, 0, 4, 2);
    CHECK((s.shape == Shape{3, 2}));
    for (std::size_t i = 0; i < 3; ++i) CHECK(s.at({i, 0}) == m.at({i, 0}) && s.at({i, 1}) == m.at({i, 2}));
    const Tensor<double> r = ts::sliceAxis(m, 1, 3, -1, -3);
    CHECK((r.shape == Shape{3, 2}) && r.at({2, 0}) == m.at({2, 3}) && r.at({2, 1}) == m.at({2, 0}));
    // concatenate: every refusal, then a join along each axis against the parts, with an empty part.
    CHECK_THROWS_MSG(ts::concatenate<double>({}, 0), "concatenate needs at least one tensor");
    CHECK_THROWS_MSG(ts::concatenate<double>({&m}, 2), "concatenate: axis 2 is out of range for a tensor of rank 2");
    const Tensor<double> v = iota({4}), other = iota({2, 4}, 100.0), none(Shape{0, 4}), narrow = iota({3, 1}, 50.0);
    CHECK_THROWS_MSG(ts::concatenate<double>({&m, &v}, 0), "concatenate: tensors must have the same rank");
    CHECK_THROWS_MSG(ts::concatenate<double>({&m, &narrow}, 0), "concatenate: shapes differ off the join axis");
    const Tensor<double> rows = ts::concatenate<double>({&m, &none, &other}, 0);
    CHECK((rows.shape == Shape{5, 4}));
    for (std::size_t j = 0; j < 4; ++j) {
        for (std::size_t i = 0; i < 3; ++i) CHECK(rows.at({i, j}) == m.at({i, j}));
        for (std::size_t i = 0; i < 2; ++i) CHECK(rows.at({3 + i, j}) == other.at({i, j}));
    }
    const Tensor<double> cols = ts::concatenate<double>({&narrow, &m}, 1);
    CHECK((cols.shape == Shape{3, 5}));
    for (std::size_t i = 0; i < 3; ++i) {
        CHECK(cols.at({i, 0}) == narrow.at({i, 0}));
        for (std::size_t j = 0; j < 4; ++j) CHECK(cols.at({i, 1 + j}) == m.at({i, j}));
    }
    CHECK(ts::concatenate<double>({&m}, 0).data == m.data);
    // takeAxis0: rows by index, negatives from the end, repeats, the empty list; out of range either way throws.
    CHECK_THROWS_MSG(ts::takeAxis0(Tensor<double>(Shape{}, 1.0), {0}), "cannot index a 0-D tensor");
    const Tensor<double> picked = ts::takeAxis0(m, {2, -3, 2, -1});
    CHECK((picked.shape == Shape{4, 4}));
    const std::size_t want[] = {2, 0, 2, 2};
    for (std::size_t i = 0; i < 4; ++i)
        for (std::size_t j = 0; j < 4; ++j) CHECK(picked.at({i, j}) == m.at({want[i], j}));
    CHECK((ts::takeAxis0(m, {}).shape == Shape{0, 4}));
    for (std::int64_t bad : {std::int64_t{3}, std::int64_t{-4}, std::numeric_limits<std::int64_t>::max(),
                             std::numeric_limits<std::int64_t>::min()})
        CHECK_THROWS_MSG(ts::takeAxis0(m, {0, bad}), ("Tensor index " + std::to_string(bad) + " is out of range for axis 0 of shape [3, 4]").c_str());
    CHECK_THROWS_MSG(ts::takeAxis0(Tensor<double>(Shape{0, 2}), {0}), "Tensor index 0 is out of range for axis 0 of shape [0, 2]");
    CHECK((ts::takeAxis0(Tensor<double>(Shape{0, 2}), {}).shape == Shape{0, 2}));
}

}  // namespace

int main() {
    constructionAndIndexing();
    shapeOperations();
    elementwiseAndScalar();
    products();
    kronOfHugeEmptyTensorsIsTooLarge();
    reductions();
    linearAlgebra();
    structuralOperations();
    return RUN_TESTS();
}
