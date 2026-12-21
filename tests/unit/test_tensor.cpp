// The tensor engine (tensor.hpp) called directly: shapes, strides, broadcasting, the operations and their
// errors, for Float and std::complex elements. C++ because the engine is internal; the Kirito tensor module is
// tests/scripts/unit_tensor.ki, tensor_einsum_labels_backward_depth_and_gradient_warnings.ki and
// tensor_tolist_keeps_its_leaves_through_collections.ki.
#include <cmath>
#include <complex>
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

    return RUN_TESTS();
}
