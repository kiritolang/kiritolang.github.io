// Integer<->Float exact comparison pinned on the C++ helpers themselves (compareIntFloat, numericCompare,
// IntVal/FloatVal::equals, kiEquals, Object::hash), including the unordered sentinel 2 and hashes of
// non-finite Floats, none of which Kirito code can call or see. The operators, Set/Dict keys and sorting
// built on them are the golden integer_float_comparison_is_exact.ki; the other R6 regressions this file
// used to hold are tensor_einsum_labels_backward_depth_and_gradient_warnings.ki,
// native_methods_called_without_arguments.ki, regex_linear_time_and_escape_range.ki and
// complex_matrix_factories_check_dimensions.ki.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

// A local "must NOT throw" assertion (check.hpp ships CHECK + CHECK_THROWS, not its inverse).
#define CHECK_NO_THROW(expr)                                                     \
    do {                                                                         \
        try { (void)(expr); }                                                    \
        catch (...) {                                                            \
            std::printf("FAIL %s:%d  unexpected exception: %s\n",                \
                        __FILE__, __LINE__, #expr);                              \
            ++kitest::failures;                                                  \
        }                                                                        \
    } while (0)

int main() {
    // ============================================================================================
    // Integer<->Float EXACT comparison on the C++ helpers + hash: NO lossy (double)int round-trip, so
    // magnitudes beyond 2^53 stay distinct and equality agrees with ordering and with hashing.
    // ============================================================================================
    {
        // --- the three-way helper compareIntFloat(int64, double): -1/0/+1, or 2 for UNORDERED ---
        constexpr int64_t kI53   = (int64_t(1) << 53);          // 2^53, exactly representable as double
        const double      kF53   = 9007199254740992.0;          // 2^53 as a double
        // 2^53 itself: int == float.
        CHECK(compareIntFloat(kI53, kF53) == 0);
        CHECK(intFloatEqual(kI53, kF53));
        // 2^53 + 1: the int is distinct from the float 2^53 (the lossy round-trip would say equal).
        CHECK(compareIntFloat(kI53 + 1, kF53) == 1);            // (2^53 + 1) > 2^53
        CHECK(!intFloatEqual(kI53 + 1, kF53));
        // (float 2^53) vs (int 2^53 - 1): the int is smaller.
        CHECK(compareIntFloat(kI53 - 1, kF53) == -1);

        // INT64_MAX (2^63 - 1) is NOT equal to the double 2^63 (which is the smallest double >= 2^63).
        const int64_t kMax   = std::numeric_limits<int64_t>::max();   // 2^63 - 1
        const double  kTwo63 = 9223372036854775808.0;                 // 2^63 exactly as a double
        CHECK(compareIntFloat(kMax, kTwo63) == -1);             // (2^63 - 1) < 2^63
        CHECK(!intFloatEqual(kMax, kTwo63));
        // ...and any int64 is < 2^63, while INT64_MIN == -2^63 exactly.
        const int64_t kMin = std::numeric_limits<int64_t>::min();     // -2^63
        CHECK(compareIntFloat(kMin, -kTwo63) == 0);            // INT64_MIN == -2^63.0
        CHECK(intFloatEqual(kMin, -kTwo63));
        CHECK(compareIntFloat(kMin, kTwo63) == -1);           // every int64 < 2^63
        CHECK(compareIntFloat(kMax, -kTwo63) == 1);           // every int64 > -2^63 - 1

        // A fractional float orders strictly between the floors it brackets.
        CHECK(compareIntFloat(2, 2.5) == -1);                  // 2 < 2.5
        CHECK(compareIntFloat(3, 2.5) == 1);                   // 3 > 2.5
        CHECK(compareIntFloat(0, -0.0) == 0);                  // 0 == -0.0

        // A NaN operand is UNORDERED (sentinel 2) — neither <, ==, nor >.
        const double nan = std::numeric_limits<double>::quiet_NaN();
        CHECK(compareIntFloat(0, nan) == 2);
        CHECK(compareIntFloat(kMax, nan) == 2);
        CHECK(!intFloatEqual(0, nan));

        // +inf is above every int64, -inf below every int64 (never equal, never UNORDERED).
        const double inf = std::numeric_limits<double>::infinity();
        CHECK(compareIntFloat(kMax, inf) == -1);
        CHECK(compareIntFloat(kMin, -inf) == 1);
        CHECK(compareIntFloat(0, inf) == -1);
        CHECK(compareIntFloat(0, -inf) == 1);
    }
    {
        // --- numericCompare(const Object&, const Object&): the Object-level dispatch, both operand
        //     orders, used by the `<,<=,>,>=` operators and kiLessThan/sort ---
        KiritoVM vm;
        Handle i53p1 = vm.makeInt((int64_t(1) << 53) + 1);
        Handle f53   = vm.makeFloat(9007199254740992.0);       // 2^53
        const Object& I = vm.arena().deref(i53p1);
        const Object& F = vm.arena().deref(f53);
        CHECK(numericCompare(I, F) == 1);                      // (2^53 + 1) > 2^53  (Integer, Float)
        CHECK(numericCompare(F, I) == -1);                     // 2^53 < (2^53 + 1)  (Float, Integer) — sense flipped
        // Integer/Integer.
        Handle a = vm.makeInt(5), b = vm.makeInt(7);
        CHECK(numericCompare(vm.arena().deref(a), vm.arena().deref(b)) == -1);
        CHECK(numericCompare(vm.arena().deref(b), vm.arena().deref(a)) == 1);
        CHECK(numericCompare(vm.arena().deref(a), vm.arena().deref(a)) == 0);
        // Float/Float exact.
        Handle p = vm.makeFloat(1.5), q = vm.makeFloat(1.5);
        CHECK(numericCompare(vm.arena().deref(p), vm.arena().deref(q)) == 0);
        // A NaN operand stays UNORDERED in either position.
        Handle nanH = vm.makeFloat(std::numeric_limits<double>::quiet_NaN());
        CHECK(numericCompare(vm.arena().deref(nanH), vm.arena().deref(a)) == 2);
        CHECK(numericCompare(vm.arena().deref(a), vm.arena().deref(nanH)) == 2);
    }
    {
        // --- IntVal::equals / FloatVal::equals are symmetric and EXACT across the boundary ---
        KiritoVM vm;
        Handle i1 = vm.makeInt(1), f1 = vm.makeFloat(1.0);
        const Object& I1 = vm.arena().deref(i1);
        const Object& F1 = vm.arena().deref(f1);
        CHECK(I1.equals(vm.arena(), F1));                       // 1 == 1.0
        CHECK(F1.equals(vm.arena(), I1));                       // 1.0 == 1  (symmetric)
        // 2^53 + 1 vs the float 2^53: NOT equal, both directions.
        Handle bigI = vm.makeInt((int64_t(1) << 53) + 1);
        Handle bigF = vm.makeFloat(9007199254740992.0);
        CHECK(!vm.arena().deref(bigI).equals(vm.arena(), vm.arena().deref(bigF)));
        CHECK(!vm.arena().deref(bigF).equals(vm.arena(), vm.arena().deref(bigI)));
        // kiEquals (the operator path) agrees.
        CHECK(kiEquals(vm, i1, f1));
        CHECK(!kiEquals(vm, bigI, bigF));
    }
    {
        // --- FloatVal::hash maps an integral float in [-2^63, 2^63) to the int hash, so `==` agrees
        //     with hashing (a Set/Dict key works) — distinct-but-close floats stay distinct keys ---
        KiritoVM vm;
        auto H = [&](Handle h) { return vm.arena().deref(h).hash(); };
        // 1 and 1.0 hash equal.
        CHECK(H(vm.makeInt(1)) == H(vm.makeFloat(1.0)));
        // 0 and 0.0 (and -0.0) hash equal.
        CHECK(H(vm.makeInt(0)) == H(vm.makeFloat(0.0)));
        CHECK(H(vm.makeInt(0)) == H(vm.makeFloat(-0.0)));
        // a large exact integral float matches its Integer.
        CHECK(H(vm.makeInt(int64_t(1) << 53)) == H(vm.makeFloat(9007199254740992.0)));
        CHECK(H(vm.makeInt(-12345678)) == H(vm.makeFloat(-12345678.0)));
        // a NON-integral float must hash consistently with itself.
        CHECK(H(vm.makeFloat(2.5)) == H(vm.makeFloat(2.5)));
        // out-of-range / non-finite integral cases fall through to the double hash without crashing.
        CHECK_NO_THROW(H(vm.makeFloat(std::numeric_limits<double>::infinity())));
        CHECK_NO_THROW(H(vm.makeFloat(std::numeric_limits<double>::quiet_NaN())));
        // 2^63 (out of the [-2^63, 2^63) range) is integral but must NOT map to an int hash; it just
        // hashes as a double, consistently.
        CHECK(H(vm.makeFloat(9223372036854775808.0)) == H(vm.makeFloat(9223372036854775808.0)));
    }
    return RUN_TESTS();
}
