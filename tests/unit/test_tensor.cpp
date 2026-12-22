// The tensor engine (tensor.hpp) called directly: shapes, strides, broadcasting, the operations and their
// errors, for Float and std::complex elements. C++ because the engine is internal; the Kirito tensor module is
// tests/scripts/unit_tensor.ki, tensor_einsum_labels_backward_depth_and_gradient_warnings.ki and
// tensor_tolist_keeps_its_leaves_through_collections.ki.
#include <cmath>
#include <complex>
#include <cstdint>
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
    CHECK_THROWS(tensor::broadcastShapes({2, 3}, {4}));

    // construction + indexing
    Tensor<double> a({2, 3}, {1, 2, 3, 4, 5, 6});
    CHECK(a.ndim() == 2 && a.size() == 6);
    CHECK(a.at({1, 2}) == 6.0);
    CHECK_THROWS_MSG(a.at({2, 0}), "tensor index out of range");            // out of range
    CHECK_THROWS_MSG((Tensor<double>({2, 2}, {1, 2, 3})), "tensor data size does not match its shape");

    // reshape / flatten / transpose / permute
    CHECK(tensor::reshape(a, {3, 2}).shape == Shape({3, 2}));
    CHECK_THROWS(tensor::reshape(a, {4, 2}));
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

    return RUN_TESTS();
}
