# a-num: numerics audit (binary: source before 65842d4; every finding below re-checked as unfixed in HEAD 65842d4's source)

Regression tests: `tests/`. Each fails on the audited binary and its expected output was derived independently. No fix was compiled.
Lines are HEAD `src/kirito/`.

## HIGH
**N1 Heap overflow in `Matrix.apply` / `ComplexMatrix.apply`** (stdlib_matrix.hpp:~238, stdlib_complex.hpp:~436)
A callback that calls `m._setstate_([1, 1000, ...])` on the mapped matrix: ASan heap-buffer-overflow WRITE, SIGSEGV in release.
Cause: the loop bound `m.data().size()` is re-read after each call, `out` keeps the old size. Fix: `const auto src = m.data();` (copy, as
Tensor.apply does), loop over `src`. Test spec_matrix_apply_callback_resizes.

**N2 `tensor.stack` over a lazy source: "dangling handle (stale generation)"** (stdlib_tensor.hpp readTensorList, ~2643)
`tensor.stack(map(Function(i): return tensor.full([2], i), range(20000)))` fails at the default GC threshold.
Cause: readTensorList returns bare Handles whose roots (the Values) died; g_stack then allocates. Fix: take a `RootScope&` and
`hs.push_back(rs.add(e.handle()))`; callers own the scope. Test spec_tensor_stack_lazy_source.

**N3 Float `//` disagrees with `%`** (runtime.hpp numericBinary FloorDiv; stdlib_tensor.hpp ewFloat, ewFloatScalar)
`1.0 // 0.1` = 10.0 with `1.0 % 0.1` = 0.0999...; expected 9.0. `-1.0 // inf` = -0.0, expected -1.0. Breaks the documented
`a % b == a - (a // b) * b` for numbers, divmod and tensors. Cause: floor(x/y) after x/y was rounded. Fix: one `floorDivD` beside `floorModD`
in common.hpp, used by all four sites:
    double r = fmod(x, y), q = (x - r) / y;
    if (r != 0 && (r < 0) != (y < 0)) q -= 1;
    if (q == 0) return copysign(0.0, x / y);
    double f = floor(q); return q - f > 0.5 ? f + 1 : f;
Side effect: `inf // 3` becomes NaN (as Python), now inf. Test spec_float_floor_division_matches_modulo.

**N4 Overlapping self-assignment corrupts a tensor** (stdlib_tensor.hpp setItem, basicIdx branch)
`a[::-1] = a` on [1,2,3,4] gives [1,2,2,1], expected [4,3,2,1]. Cause: source and target are the same buffer. Fix: if `vt == this`, read from a copy.
Test spec_tensor_assign_overlapping_self.

## MED
**N5 `int.isprobableprime(n, rounds)` / `randomprime`: rounds truncated to int** (stdlib_int.hpp, three static_cast<int>(rounds))
rounds = 2**31 or 2**32 runs zero rounds: 41*43 is "prime"; 40 of 50 `randomprime(64, 2**32)` were composite. Fix: int64_t rounds throughout.
Test spec_prime_huge_round_count.

**N6 `inv` returns garbage for singular matrices that `det` and `solve` reject** (tensor.hpp inverse)
Rows [-.3,.7,-.5],[-.1,.3,.9],[-.3,.7,-.5]: det 0.0, solve throws, inv returns entries of 2e16. Random matrices with two equal rows:
inv accepted 1/7/14 of 3000 for n = 3/4/5, solve and det none. Cause: second elimination with its own rounding (SSOT). Fix: inverse = luFactor +
"singular" throw + luSolve(f, identity); delete Gauss-Jordan. Last digits change; docs name Gauss-Jordan (matrix, complex).
Test spec_inverse_rejects_singular.

**N7 `tensor.norm` with ord inf / -inf ignores NaN** (normT): norm([nan, 1], inf) = 1.0, expected nan (ord 1, 2, 3 give nan).
Cause: std::max/min. Fix: fold with nanpropMax/nanpropMin. Test spec_tensor_norm_keeps_nan.

**N8 NaN gradient of `x ** 0` at x = 0** (g_pow, g_powT): d = 0 * pow(0, -1) = NaN, expected 0. Fix: exponent 0 -> gradient 0.
Test spec_tensor_gradient_edge_values (also N12, N13).

**N9 `linspace` does not end at `stop`** (stdlib_tensor.hpp linspace): 498 of 1999 random ranges miss it, some beyond it, so
`linspace(0.2, 1.0, 4).asin()` throws a domain error. Docs: both ends included. Fix: `if (n > 1) data[n - 1] = stop;`.
Test spec_tensor_linspace_ends_at_stop.

**N10 `round(Integer)` goes through Float** (runtime.hpp round): round(2**53+1) = 2**53; round(2**63-1) throws. Same defect as floor/ceil, fixed in
65842d4. Fix: without ndigits return an Integer argument itself. Test spec_round_large_integer.

**N11 BigInt `/` beyond the Float range** (toDouble, BinOp::Div): 10**400 / 10**399 = nan (silent), expected 10.0. Also up to a few ulp off below
that range (186 of 1549 random pairs) because toDouble rounds at every limb. Fix: shift so the integer quotient has 55-56 bits, OR the remainder in as a
sticky bit, convert, ldexp; toDouble(n) = ratio(n, 1). Adjust the docs sentence "a huge operand becomes inf". Test spec_bigint_huge_division.

## LOW
- **N12** Gradient of `a / b` throws "tensor division by zero" when b*b underflows (b = 1e-170). Fix: -(g / b) * (a / b).
- **N13** backward through a size-1 operand broadcast against an empty one throws "zero-size reduction". Fix: sumTo passes identity 0.0.
- **N14** `isprime` falls off a cliff at 2**63: 1.65 s for 9223372036854775783, over 58 s (killed) for 9223372036854775837. Fix: isPrimeExact
  tests toUint64, not toInt64. Test spec_isprime_above_int64.
- **N15** Entering one `nograd()` object twice (nested) leaves tracking off for good. Fix: keep a stack of previous states. Test spec_tensor_nograd_reused.
- **N16** `tensor.Tensor(l)` with `l[0] = l` loops until bad_alloc (19 s with a 4 GB limit). Fix: move the rank check into the while loop.
  Test tensor_self_containing_list (.experr).
- **N17** `broadcastto` and `where` turn -0.0 into 0.0 (broadcast by adding zeros). Fix: elementwise with `[](T, T y) { return y; }`.
  Test spec_tensor_broadcast_keeps_negative_zero.
- **N18** `uniform(-1e308, 1e308)` returns inf; it can return b (docs say `[a, b)`: 504 of 1000 for a 1-ulp range); a > b is accepted, and a > b and
  `gauss(sigma=0)` violate std::*_distribution preconditions (abort under _GLIBCXX_ASSERTIONS). Fix: a + (b-a)*random(), scaled by halves on
  overflow; throw on a > b (decision); sigma 0 returns mu; docs `[a, b]`. Test spec_random_uniform_bounds.
- **N19** (test spec_numeric_nan_and_limits) `Tensor([nan]).angle()` = 0; `searchsorted(a, nan)` = 0 though NaN sorts last; median of
  [1e308, 1.2e308] = inf (use std::midpoint); math.degrees(2e306) and radians(1e308) overflow (multiply by the precomputed ratio);
  Complex(2.0**53, 0) == 2**53+1 is True though the Float comparison is exact (use intFloatEqual).
- **N20** Zero-element tensors/matrices with a huge dimension loop over it: zeros([2**40, 0]) in matmul, sort, argsort, String hang. Fix: return early
  when the output has no elements; String has no cheap fix short of a cap.
- **N21** `a % b` / `a // b` where only b tracks gradients detaches without the documented warning. Fix: warnDetach(*ot) as arithmetic does.
- **N22** `requiresgrad(None)` switches tracking off, though inspect shows `flag = None`. Tensor._setstate_ accepts any dtype name as Float.
  clip with a NaN bound ignores the bound. `math.prod([2**62, 2, -1])` throws though the result fits.
- **N23** Docs (10-stdlib.md): line 455 "about 40 million decimal digits" is about 10 million; math section still says floor and ceil lose precision.
- **N24** tests/scripts/labx_random.ki:204 `assert True` cannot fail; assert that the List is still [].

## Verified correct
- Integer/Float: 13 operators over 60x60 adversarial operands against Python: all equal except N3 and the sign of a zero `%` result (0.0 for -0.0);
  6000 folded constants = run time; --no-inline = normal. pow with modulus (505), shl/shr (300), round with digits against Decimal (3018), ties.
- BigInt: 1549 pairs x + - * // % < == gcd lcm isqrt bitlength toint modinv modpow pow against Python. Primality: isprime, isprobableprime
  to 3000, isprimeaks to 400, 40-bit randoms, Carmichael numbers. wide_int remainder: algorithm replayed in Python, 200000 cases.
- math: 30 unary functions x 50 values, 5 binary x 2500: within 2 ulp of Python, documented domain policy (lgamma differs from Python near its zeros).
  complex: 16 functions and + - * / against cmath, including branch cuts and signed zeros.
- tensor against a pure Python reference, bitwise, with NaN, inf, -0.0, subnormal, empty and 0-D: about 44000 cases in 4 seeds (broadcasting, comparisons,
  reductions, var/std/median/arg*, cumulative, sort, slice, take, repeat, tile, permute, basic index get/set, batched matmul up to k = 9 for the four-row
  kernel). Only N17. einsum (102); complex matmul/reductions/det/inverse/solve (400).
- solve/inv/det against exact Fractions (250 systems, scales 1e-200 to 1e150): error / condition <= 1.3e-16.
- Autograd: 155 expressions x 3 seeds against central differences; accumulation, repeated backward, seeds, detach.
- random: both engines, randint, randrange, shuffle, sample, choices reproduced exactly in Python (948 checks, edge seeds and ranges); moments of the Float
  distributions (200000 draws each); randombelow counts; serialization continues the stream.
- ki-asan --gc-threshold 1: 115 error/huge-shape cases, 155 gradients, a tensor case file and lazy sources: only N1 and N2.
- Complexity at n, 2n, 4n: 40 operations as expected (BigInt multiplication, division, parsing, printing quadratic, as its comment says).

## Not covered
32-bit binaries and Windows (no binary; only wide_int by replay), tensors near the 2**26 limit, quality of gauss/expovariate tails,
aks beyond 1009, other platforms' FMA contraction, fixes not compiled.
