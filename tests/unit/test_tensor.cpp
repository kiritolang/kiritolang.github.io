// The tensor engine (tensor.hpp) called directly: shapes, strides, broadcasting, the operations and their
// errors, for Float and std::complex elements. C++ because the engine is internal; the Kirito tensor module is
// tests/scripts/unit_tensor.ki, tensor_einsum_labels_backward_depth_and_gradient_warnings.ki and
// tensor_tolist_keeps_its_leaves_through_collections.ki.
#include <cmath>
#include <complex>
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "../check.hpp"
#include "kirito.hpp"
#include "kirito/tensor.hpp"

using namespace kirito;
using tensor::Shape;
using tensor::Tensor;

int main() {
    // ===== the engine (tensor.hpp), tested directly =====================================
    // shape / strides / numel
    CHECK(tensor::numel({2, 3, 4}) == 24);
    CHECK(tensor::rowMajorStrides({2, 3, 4}) == Shape({12, 4, 1}));

    // broadcasting rules
    CHECK(tensor::broadcastShapes({2, 3}, {3}) == Shape({2, 3}));
    CHECK(tensor::broadcastShapes({2, 1}, {1, 3}) == Shape({2, 3}));
    CHECK_THROWS_MSG(tensor::broadcastShapes({2, 3}, {4}), "tensors are not broadcastable to a common shape");

    // construction + indexing
    Tensor<double> a({2, 3}, {1, 2, 3, 4, 5, 6});
    CHECK(a.ndim() == 2 && a.size() == 6);
    CHECK(a.at({1, 2}) == 6.0);
    CHECK_THROWS_MSG(a.at({2, 0}), "Tensor index 2 is out of range for axis 0 of shape [2, 3]");            // out of range
    CHECK_THROWS_MSG((Tensor<double>({2, 2}, {1, 2, 3})), "tensor data size does not match its shape");

    // reshape / flatten / transpose / permute
    CHECK(tensor::reshape(a, {3, 2}).shape == Shape({3, 2}));
    CHECK_THROWS_MSG(tensor::reshape(a, {4, 2}), "reshape: cannot reshape a tensor of shape [2, 3] (6 elements) to [4, 2]");
    CHECK(tensor::flatten(a).shape == Shape({6}));
    auto at = tensor::transpose(a);       // 3x2
    CHECK(at.shape == Shape({3, 2}));
    CHECK(at.at({0, 1}) == 4.0 && at.at({2, 0}) == 3.0);
    CHECK(tensor::permute(a, {1, 0}).at({2, 0}) == 3.0);
    CHECK_THROWS_MSG(tensor::permute(a, {0, 0}), "permute: axes must be a permutation");  // not a permutation

    // elementwise (with broadcasting) + scalar
    CHECK(tensor::add(a, a).at({1, 2}) == 12.0);
    Tensor<double> row({1, 3}, {10, 20, 30});
    CHECK(tensor::add(a, row).at({1, 0}) == 14.0);   // broadcast the row
    CHECK(tensor::scalarOp(a, 2.0, '*').at({0, 1}) == 4.0);
    CHECK_THROWS_MSG(tensor::div(a, Tensor<double>({2, 3}, {0, 1, 1, 1, 1, 1})), "tensor division by zero");

    // matmul (2-D) and batched
    Tensor<double> p({2, 2}, {1, 2, 3, 4}), q({2, 2}, {5, 6, 7, 8});
    auto pq = tensor::matmul(p, q);
    CHECK(pq.at({0, 0}) == 19.0 && pq.at({1, 1}) == 50.0);
    CHECK_THROWS_MSG(tensor::matmul(p, Tensor<double>({3, 2})), "matmul: inner dimensions differ");
    Tensor<double> batch({2, 2, 2}, {1, 0, 0, 1, 2, 0, 0, 2});  // two diagonal matrices
    CHECK(tensor::matmul(batch, batch).shape == Shape({2, 2, 2}));

    // dot, reductions
    CHECK(tensor::dot(Tensor<double>({3}, {1, 2, 3}), Tensor<double>({3}, {4, 5, 6})) == 32.0);
    CHECK(tensor::sumAll(a) == 21.0);
    CHECK(tensor::minAll(a) == 1.0 && tensor::maxAll(a) == 6.0);
    auto s0 = tensor::reduceAxis(a, 0, [](double x, double y) { return x + y; });
    CHECK(s0.shape == Shape({3}) && s0.at({0}) == 5.0 && s0.at({2}) == 9.0);

    // linear algebra (square 2-D)
    Tensor<double> A({2, 2}, {1, 2, 3, 4});
    CHECK(tensor::determinant(A) == -2.0);
    CHECK(tensor::trace(A) == 5.0);
    auto inv = tensor::inverse(A);
    auto I = tensor::matmul(A, inv);                // ~ identity
    CHECK(std::fabs(I.at({0, 0}) - 1.0) < 1e-9 && std::fabs(I.at({0, 1})) < 1e-9);
    CHECK_THROWS_MSG(tensor::inverse(Tensor<double>({2, 2}, {1, 2, 2, 4})), "matrix is singular (no inverse)");
    CHECK_THROWS_MSG(tensor::determinant(Tensor<double>({2, 3})), "determinant requires a square 2-D tensor");

    // new engine ops: slice / flip / concatenate / take / cumulative / solve / outer / kron
    CHECK(tensor::sliceAxis(A, 0, 0, 1, 1).shape == Shape({1, 2}));
    CHECK(tensor::flip(Tensor<double>({3}, {1, 2, 3}), 0).data == std::vector<double>({3, 2, 1}));
    {
        Tensor<double> r0({1, 2}, {1, 2}), r1({1, 2}, {3, 4});
        CHECK(tensor::concatenate<double>({&r0, &r1}, 0).shape == Shape({2, 2}));
    }
    CHECK(tensor::takeAxis0(A, {1, 0}).at({0, 0}) == 3.0);
    CHECK(tensor::cumulative(Tensor<double>({3}, {1, 1, 1}), 0, [](double x, double y) { return x + y; }).data == std::vector<double>({1, 2, 3}));
    {
        Tensor<double> S({2, 2}, {2, 0, 0, 4}), rhs({2, 1}, {2, 8});
        auto x = tensor::solve(S, rhs);                 // [1, 2]
        CHECK(std::fabs(x.at({0, 0}) - 1.0) < 1e-9 && std::fabs(x.at({1, 0}) - 2.0) < 1e-9);
    }
    CHECK(tensor::outer(Tensor<double>({2}, {1, 2}), Tensor<double>({2}, {3, 4})).at({1, 1}) == 8.0);
    CHECK(tensor::kron(tensor::Tensor<double>({2, 2}, {1, 0, 0, 1}), Tensor<double>({2, 2}, {1, 1, 1, 1})).shape == Shape({4, 4}));

    // complex element type: the same engine, instantiated for std::complex<double>
    using cd = std::complex<double>;
    Tensor<cd> z({2, 2}, {cd(1, 1), cd(2, 0), cd(0, 1), cd(1, -1)});
    CHECK(tensor::determinant(z) == cd(2, -2));     // (1+i)(1-i) - 2i = 2 - 2i
    CHECK_THROWS_MSG(tensor::minAll(z), "min is not defined");                // complex is unordered

    // ===== the documented engine helpers the operations above build on (docs/pages/11-cpp-api.md, section 19) =====
    // checkedNumel: the element count, or TensorError past kMaxElems elements or kMaxRank dimensions; a zero
    // dimension makes an empty tensor, but the other dimensions are still held to the cap.
    CHECK(tensor::checkedNumel({}) == 1 && tensor::checkedNumel({3, 4}) == 12 && tensor::checkedNumel({0, 5}) == 0);
    CHECK(tensor::checkedNumel({tensor::kMaxElems}) == tensor::kMaxElems);
    CHECK_THROWS_MSG(tensor::checkedNumel({tensor::kMaxElems + 1}), "Tensor too large");
    CHECK_THROWS_MSG(tensor::checkedNumel({1u << 20, 1u << 20}), "Tensor too large");
    CHECK_THROWS_MSG(tensor::checkedNumel({SIZE_MAX, 2}), "Tensor too large");
    CHECK(tensor::checkedNumel({0, tensor::kMaxElems}) == 0 && tensor::checkedNumel(Shape(64, 1)) == 1);
    CHECK_THROWS_MSG(tensor::checkedNumel({0, tensor::kMaxElems + 1}), "Tensor too large");   // they bound loops too
    CHECK_THROWS_MSG(tensor::checkedNumel(Shape(65, 1)), "Tensor has too many dimensions (max 64)");
    // nanpropMax / nanpropMin: a NaN on either side wins; otherwise the larger / smaller.
    const double qnan = std::nan("");
    CHECK(std::isnan(tensor::nanpropMax(qnan, 1.0)) && std::isnan(tensor::nanpropMax(1.0, qnan)));
    CHECK(std::isnan(tensor::nanpropMin(qnan, 1.0)) && std::isnan(tensor::nanpropMin(1.0, qnan)));
    CHECK(tensor::nanpropMax(-2.0, 3.0) == 3.0 && tensor::nanpropMin(-2.0, 3.0) == -2.0 && tensor::nanpropMax(4, 9) == 9);
    // matmulIKJ: O += A·B with each output adding its products in ascending order of the shared index, so it equals
    // the plain triple loop bit for bit (seeded random operands, shapes around the unrolled step of 4).
    {
        std::mt19937_64 rng(1222);
        std::uniform_real_distribution<double> u(-1e3, 1e3);
        for (std::size_t m : {1u, 3u}) for (std::size_t k : {0u, 1u, 4u, 7u, 9u}) for (std::size_t n : {1u, 5u}) {
            std::vector<double> lhs(m * k), rhs(k * n), O(m * n), want(m * n);
            for (auto& x : lhs) x = u(rng);
            for (auto& x : rhs) x = u(rng);
            for (std::size_t i = 0; i < m * n; ++i) O[i] = want[i] = u(rng);   // O is added to, not overwritten
            tensor::kernels::matmulIKJ(lhs.data(), rhs.data(), O.data(), m, k, n);
            for (std::size_t i = 0; i < m; ++i)
                for (std::size_t j = 0; j < n; ++j)
                    for (std::size_t s = 0; s < k; ++s) want[i * n + j] = want[i * n + j] + lhs[i * k + s] * rhs[s * n + j];
            CHECK(O == want);
        }
    }
    // luFactor / luSolve: PA = LU once, then each right-hand side in O(n^2); A · X reproduces B. A singular matrix
    // is flagged, not divided by.
    {
        Tensor<double> m3({3, 3}, {2, 1, 1, 4, -6, 0, -2, 7, 2});
        Tensor<double> rhs({3, 2}, {5, 1, -2, 0, 9, 3});
        const auto f = tensor::luFactor(m3);
        CHECK(!f.singular && f.n == 3 && f.pivotRow[0] == 1);                 // |4| is the largest first pivot
        const Tensor<double> x = tensor::luSolve(f, rhs);
        const Tensor<double> back = tensor::matmul(m3, x);
        for (std::size_t i = 0; i < 6; ++i) CHECK(std::abs(back.data[i] - rhs.data[i]) < 1e-12);
        CHECK(tensor::luFactor(Tensor<double>({2, 2}, {1, 2, 2, 4})).singular);
        CHECK(tensor::luFactor(Tensor<double>({2, 2}, {0, 0, 0, 0})).singular);
        CHECK_THROWS_MSG(tensor::luFactor(Tensor<double>({2, 2}, {1, INFINITY, 0, 1})), "non-finite");
        CHECK_THROWS_MSG(tensor::luFactor(Tensor<double>({2, 2}, {1, qnan, 0, 1})), "non-finite");
        Tensor<std::complex<double>> zc({2, 2}, {{0, 1}, {1, 0}, {1, 0}, {0, 1}});   // det = i*i - 1 = -2
        const auto fz = tensor::luFactor(zc);
        CHECK(!fz.singular);
        const auto xz = tensor::luSolve(fz, Tensor<std::complex<double>>({2, 1}, {{1, 0}, {0, 0}}));
        const auto bz = tensor::matmul(zc, xz);
        CHECK(std::abs(bz.data[0] - std::complex<double>(1, 0)) < 1e-12 && std::abs(bz.data[1]) < 1e-12);
    }

    {   // sliceAxis / slicePicks from C++: the bounds are the resolved ones Kirito slicing produces, and others throw
        // (C++ because these are the public engine API with no Kirito surface of their own; Kirito slicing clamps
        // its bounds before it calls them). sliceAxis(t3, 0, 0, 10, 1) read past the buffer, and slicePicks with
        // INT64 extremes overflowed a signed integer.
        const Tensor<double> t3({3}, {1, 2, 3});
        CHECK_THROWS_MSG(tensor::sliceAxis(t3, 0, 0, 10, 1),
                         "slice bounds out of range: start 0, stop 10, step 1 on an axis of length 3");
        CHECK_THROWS_MSG(tensor::sliceAxis(t3, 0, -1, 2, 1), "slice bounds out of range");
        CHECK_THROWS_MSG(tensor::sliceAxis(t3, 0, 3, -1, -1), "slice bounds out of range");
        CHECK_THROWS_MSG(tensor::sliceAxis(t3, 0, 2, -2, -1), "slice bounds out of range");
        CHECK_THROWS_MSG(tensor::sliceAxis(t3, 0, INT64_MIN, INT64_MAX, 1), "slice bounds out of range");
        CHECK_THROWS_MSG(tensor::sliceAxis(t3, 0, 0, 3, 0), "slice step cannot be zero");
        CHECK_THROWS_MSG(tensor::sliceAxis(t3, 1, 0, 1, 1), "sliceAxis: axis 1 is out of range for a tensor of rank 1");
        CHECK(tensor::sliceAxis(t3, 0, 0, 3, 1).data == std::vector<double>({1, 2, 3}));
        CHECK(tensor::sliceAxis(t3, 0, 3, 0, 1).size() == 0);                        // stop behind start: empty
        CHECK(tensor::sliceAxis(t3, 0, 2, -1, -1).data == std::vector<double>({3, 2, 1}));   // -1: before index 0
        CHECK(tensor::sliceAxis(t3, 0, 2, -1, -2).data == std::vector<double>({3, 1}));
        CHECK(tensor::sliceAxis(t3, 0, 1, 3, INT64_MAX).data == std::vector<double>({2}));
        CHECK(tensor::sliceAxis(t3, 0, 2, -1, INT64_MIN).data == std::vector<double>({3}));
        CHECK(tensor::flip(Tensor<double>({0}), 0).size() == 0);
        CHECK(tensor::slicePicks(INT64_MIN, INT64_MIN + 3, 1) ==
              std::vector<std::int64_t>({INT64_MIN, INT64_MIN + 1, INT64_MIN + 2}));
        CHECK(tensor::slicePicks(INT64_MAX, INT64_MAX - 2, -1) ==
              std::vector<std::int64_t>({INT64_MAX, INT64_MAX - 1}));
        CHECK(tensor::slicePicks(INT64_MIN, INT64_MAX, INT64_MAX).size() == 3);
        CHECK(tensor::slicePicks(INT64_MAX, INT64_MIN, INT64_MIN).size() == 2);
        CHECK(tensor::slicePicks(5, 5, 1).empty() && tensor::slicePicks(5, 9, -1).empty());
        CHECK_THROWS_MSG(tensor::slicePicks(INT64_MIN, INT64_MAX, 1), "Tensor too large");
        CHECK_THROWS_MSG(tensor::slicePicks(0, 1, 0), "slice step cannot be zero");
    }
    // The rest of the documented engine surface, each against an independent loop: the contiguous kernels (any lane
    // order for the elementwise ones, strict left-to-right folds for the order-sensitive ones, checked bit for bit on
    // values where the order changes the rounding), the strided gather, isScalar, mapUnary, negate, prodAll,
    // maxAbsElem, unravel and slicePicks.
    {
        namespace kn = tensor::kernels;
        std::mt19937_64 rng(1223);
        std::uniform_real_distribution<double> u(-1e6, 1e6);
        for (std::size_t n : {0u, 1u, 7u, 64u}) {
            std::vector<double> va(n), vb(n), vc(n), out(n, -1.0);
            for (auto& x : va) x = u(rng);
            for (auto& x : vb) x = u(rng);
            for (auto& x : vc) x = u(rng);
            kn::mapUnaryContig(va.data(), out.data(), n, [](double x) { return x * 3.0 - 1.0; });
            for (std::size_t i = 0; i < n; ++i) CHECK(out[i] == va[i] * 3.0 - 1.0);
            kn::ewiseBinaryContig(va.data(), vb.data(), out.data(), n, [](double x, double y) { return x / y; });
            for (std::size_t i = 0; i < n; ++i) CHECK(out[i] == va[i] / vb[i]);
            kn::ewiseTernaryContig(va.data(), vb.data(), vc.data(), out.data(), n,
                                   [](double x, double y, double w) { return x * y + w; });
            for (std::size_t i = 0; i < n; ++i) CHECK(out[i] == va[i] * vb[i] + vc[i]);
            double sum = 0.5, dot = 0.0;
            for (std::size_t i = 0; i < n; ++i) { sum = sum + va[i]; dot += va[i] * vb[i]; }
            CHECK(kn::reduceContig(va.data(), n, [](double x, double y) { return x + y; }, 0.5) == sum);
            CHECK(kn::dotContig(va.data(), vb.data(), n) == dot);
        }
        // A fold whose rounding depends on its order: 1e16 + 1 + 1 ... from the left loses every 1.
        std::vector<double> big{1e16, 1.0, 1.0, 1.0, 1.0};
        CHECK(kn::reduceContig(big.data(), big.size(), [](double x, double y) { return x + y; }, 0.0) == 1e16);
        CHECK(kn::dotContig(big.data(), std::vector<double>(5, 1.0).data(), 5) == 1e16);
        // reduceStrided over one column of a 3x4 row3-major block, with and without an identity.
        std::vector<double> block(12);
        for (std::size_t i = 0; i < 12; ++i) block[i] = static_cast<double>(i * i) - 20.0;
        const auto add = [](double x, double y) { return x + y; };
        const double zero = 0.0, ten = 10.0;
        for (std::size_t col = 0; col < 4; ++col) {
            const double want = block[col] + block[4 + col] + block[8 + col];
            CHECK(kn::reduceStrided(block.data() + col, 3, 4, add, &zero) == want);
            CHECK(kn::reduceStrided(block.data() + col, 3, 4, add, static_cast<const double*>(nullptr)) == want);
            CHECK(kn::reduceStrided(block.data() + col, 3, 4, add, &ten) == 10.0 + want);
        }
        CHECK(kn::reduceStrided(block.data() + 2, 1, 4, add, static_cast<const double*>(nullptr)) == block[2]);   // one element: just the seed
        // gatherStrided: the transpose of the 3x4 block (out shape 4x3, strides 1 and 4), then a reversed row3.
        std::vector<double> t(12);
        const std::size_t tshape[2] = {4, 3};
        const std::ptrdiff_t tstride[2] = {1, 4};
        kn::gatherStrided(block.data(), t.data(), 12, 2, tshape, tstride, 0);
        for (std::size_t i = 0; i < 4; ++i)
            for (std::size_t j = 0; j < 3; ++j) CHECK(t[i * 3 + j] == block[j * 4 + i]);
        std::vector<double> rev(4);
        const std::size_t rshape[1] = {4};
        const std::ptrdiff_t rstride[1] = {-1};
        kn::gatherStrided(block.data(), rev.data(), 4, 1, rshape, rstride, 7);   // row3 1, last to first
        CHECK((rev == std::vector<double>{block[7], block[6], block[5], block[4]}));
        std::vector<double> none;
        kn::gatherStrided(block.data(), none.data(), 0, 1, rshape, rstride, 0);     // nothing to copy
        // The tensor-level wrappers.
        const Tensor<double> scalar(Shape{}, 2.5), row3({3}, {1.5, -4.0, 2.0});
        CHECK(scalar.isScalar() && scalar.size() == 1 && !row3.isScalar());
        CHECK((tensor::mapUnary(row3, [](double x) { return x * x; }).data == std::vector<double>{2.25, 16.0, 4.0}));
        CHECK((tensor::negate(row3).data == std::vector<double>{-1.5, 4.0, -2.0}) && tensor::negate(row3).shape == row3.shape);
        CHECK(tensor::prodAll(row3) == -12.0 && tensor::prodAll(Tensor<double>(Shape{0})) == 1.0);
        CHECK(tensor::maxAbsElem(row3) == 4.0 && tensor::maxAbsElem(Tensor<double>(Shape{0})) == 0.0);
        CHECK(tensor::maxAbsElem(Tensor<std::complex<double>>({2}, {{3, 4}, {1, 1}})) == 5.0);
        CHECK(std::isnan(tensor::prodAll(Tensor<double>({2}, {qnan, 0.0}))));
        // unravel inverts the row3-major linear index for every element of a 2x3x4 shape.
        const Shape s234{2, 3, 4};
        for (std::size_t lin = 0; lin < 24; ++lin) {
            const Shape c = tensor::unravel(lin, s234);
            CHECK(c.size() == 3 && c[0] * 12 + c[1] * 4 + c[2] == lin && c[0] < 2 && c[1] < 3 && c[2] < 4);
        }
        CHECK(tensor::unravel(0, Shape{}).empty());
        // slicePicks: the indices of a resolved slice, checked against Python's range() semantics.
        const auto picks = [](std::int64_t lo, std::int64_t hi, std::int64_t st) { return tensor::slicePicks(lo, hi, st); };
        CHECK((picks(0, 5, 1) == std::vector<std::int64_t>{0, 1, 2, 3, 4}) && (picks(1, 8, 3) == std::vector<std::int64_t>{1, 4, 7}));
        CHECK((picks(4, -1, -2) == std::vector<std::int64_t>{4, 2, 0}) && (picks(4, 0, -1) == std::vector<std::int64_t>{4, 3, 2, 1}));
        CHECK(picks(3, 3, 1).empty() && picks(5, 2, 1).empty() && picks(2, 5, -1).empty());
        CHECK((picks(0, 10, std::numeric_limits<std::int64_t>::max()) == std::vector<std::int64_t>{0}));
        CHECK((picks(9, -1, std::numeric_limits<std::int64_t>::min()) == std::vector<std::int64_t>{9}));
        for (std::int64_t lo = -1; lo <= 6; ++lo)
            for (std::int64_t hi = -1; hi <= 6; ++hi)
                for (std::int64_t st : {-3, -2, -1, 1, 2, 3}) {
                    std::vector<std::int64_t> want;
                    for (std::int64_t i = lo; st > 0 ? i < hi : i > hi; i += st) want.push_back(i);
                    CHECK(picks(lo, hi, st) == want);
                }
    }

    return RUN_TESTS();
}
