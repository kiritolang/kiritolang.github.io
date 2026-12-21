# Test review: numbers and numeric modules (area `num`)

Covers: Integer/Float operators, `math`, `int` (BigInt), `random`, `statistics`, `complex`, `matrix`, `tensor`.
Method: read the sources, then compared with independent oracles: Python int (also reduced mod 2**64), `math`,
`cmath`, `statistics`, `fractions.Fraction`, a pure-Python n-d array model I wrote for tensors, and central
finite differences for autograd. Probes ran only through ki (memory-capped) / python3 (memory-capped).

New goldens: `new/tests/scripts/` (8 files, all pass normally, with `--no-inline` and with `--gc-threshold 1`,
each under 0.1 s). Regression tests for the bugs: `new/pending-fix/tests/scripts/` (8 files). They FAIL now and
should land together with each fix.

## (a) Bugs, worst first

1. **BigInt == Float is wrong for every Float of magnitude 2**63 or more.**
   `int.pow(2, 64) == 18446744073709551616.0` gives False. So do `int.fromstring("100000000000000000000") == 1e20`
   and `int.big(3) * int.pow(2, 70) == 3.0 * 2.0 ** 70`. All three are exactly equal.
   - Cause: `BigIntVal::equals` (stdlib_int.hpp ~741) returns false once `!doubleFitsInt64(f)`.
   - Its comment calls this a rare false negative limited to powers of two, saying "any non-power-of-two huge float
     is not exactly an integer anyway". That is false: every double with magnitude at least 2**53 is an integer.
   - The behaviour is not in the public docs, and `cov_int_complex.ki:110` bakes it in.
   - Fix: for an integral finite double, build the exact Big (frexp mantissa shifted by the exponent) and `cmp`.
     `BigIntVal::hash` and `FloatVal::hash` must agree for such values: hash both from the same exact integer, or
     hash every big integral value by a canonical mod-p reduction.
   - Test: `pending-fix/.../bigint_equals_integral_float_beyond_int64.ki`, which includes Dict lookups both ways.

2. **BigInt ** negative exponent is not correctly rounded, although the docs say it is ("/ and a negative exponent
   give a Float, correctly rounded").**
   `powOp` calls `std::pow(toDouble(base), toDouble(exp))`.
   - `int.pow(2, 1030) ** -1` gives `0`. Python and the true value give 8.6916947597937554e-311. The base overflows
     to inf first.
   - `int.big(9007199254740993) ** -1` gives 1.1102230246251565e-16. The correctly rounded value is
     1.1102230246251564e-16, because the base is rounded before the division.
   - Fix: for |base| ≥ 2 and e = -exp, if `bitLength(base-1) * e > 1076` the result is ±0.0 (sign by parity).
     Otherwise return `ratio(1, powU64(base, e))`, which is already correctly rounded (verified: `big(1) / 2**1030`
     is right). Keep the ±1 shortcuts.
   - Test: `bigint_negative_power_is_correctly_rounded.ki`.

3. **statistics variance/pvariance/stdev/pstdev give NaN, or inf, where the docs promise inf, or a finite value.**
   - `st.variance([1e308, -1e308])` gives `nan`. Docs: "a variance beyond the largest Float is inf, and so is its
     square root".
   - `st.pvariance([1e154, -1e154])` gives `inf`. The true value is 1e308, which is finite (Python: 1e308).
   - Cause: `_offsets` subtracts in Float and overflows to -inf, and `_squares` squares deviations that overflow.
   - Fix: scale. If max|offset| > 2**500, compute the offsets and squares on values times 2**-600, then multiply the
     sum by 2**1200 (inf when it really overflows). Alternatively use a scaled sum of squares like hypot.
   - Test: `statistics_variance_beyond_largest_float_is_inf.ki`.

4. **`tensor.einsum` takes any character as a label.**
   - The docs say "`...` is not supported", but `T.einsum("...", T.ones([2,2,2]))` returns 2.0: it reads `...` as
     three equal labels, which is the diagonal. NumPy gives 8.0.
   - A typo `"i-j"` (for `"i->j"`) is silently read as three labels.
   - `"...i->i"` on a 2-D tensor only fails with the misleading "a subscript length does not match its operand rank".
   - Fix in `einsumT`: accept only ASCII letters as labels. Reject `.` with "einsum: '...' is not supported" and any
     other character (stray `-`, `>`, digits) with "einsum: invalid subscript character 'x'".
   - Test: `tensor_einsum_rejects_non_letter_labels.ki`.

5. **`tensor.searchsorted` does not check that its input is sorted**, though its own message says "the first tensor
   must be 1-D and sorted". `T.searchsorted(T.Tensor([3.0, 1.0, 2.0]), 2)` silently returns 2.
   - Fix: an O(n) `is_sorted(nanLast)` check that throws the existing message.
   - Alternatively, if O(n) per call is unwanted, change the message and docs to say that the result for unsorted
     input is unspecified. The CLAUDE.md rules on failing loudly argue for the check.
   - Test: `tensor_searchsorted_rejects_unsorted_input.ki`.

6. **Float `%` (and `divmod`) gives a zero remainder the sign of the dividend, not of the divisor.**
   - `6.0 % -3` gives `0.0` and `-6.0 % 3` gives `-0.0`. Python gives `-0.0` and `0.0`, and the docs say the result
     takes the sign of the divisor.
   - `-0.0 % 5` and tensor `%` behave the same way, because they share `floorModD`.
   - Fix in `floorModD` (builtins.hpp:156): `if (r == 0.0) return std::copysign(0.0, y);`.
   - Test: `float_modulo_zero_result_has_divisor_sign.ki`.

7. **BigInt(0) / negative gives `0.0`; Integer `0 / -1` gives `-0.0`.** A BigInt is documented to behave like the
   equal Integer.
   - Fix: in `ratio` (or the Div case), return `copysign(0.0, ±)` from the sign of the divisor when the numerator is
     zero.
   - Test: `bigint_zero_divided_by_negative_is_negative_zero.ki`.

8. **Complex whole-number powers are inexact.**
   - `c.i ** 2` gives `-1.0+1.22e-16i`, and `c.of(1,1) ** 2 == c.of(0,2)` is False.
   - libstdc++ computes `pow(complex, complex)` as `exp(w*log z)`. CPython multiplies for whole exponents up to 100.
   - The docs make no exactness promise, so this is a quality issue, not a contract break. `verify_complex.ki:45`
     papers over it with a tolerance under a label that says `==`.
   - Proposed fix: in `cpx::cpow`, use repeated squaring when `w` is real, whole and |w| ≤ 100, and the reciprocal for
     negative w.
   - Test: `complex_integer_power_is_exact.ki`.

9. **Smaller items, no regression test written:**
   - **Size-1 tensor assigned to a region.** Tensor region assignment accepts any size-1 tensor as a scalar:
     `A[:, 0] = T.Tensor([8.0])` and `A[:, :] = T.Tensor([[[5.0]]])` both work. The docs say "a tensor of exactly its
     shape: there is no broadcasting". The full-index path `A[0, 0] = T.Tensor(3.0)` throws "expected a number, got
     Tensor". Make the two consistent and update the docs.
   - **`math.lgamma(-inf)`** throws a domain error. Python gives inf. The docs say "the same poles", and -inf is not
     a pole.
   - **`matrix` diagnostics.** `Matrix(2)` and `Matrix([1, 2])` fail with "type 'Integer' is not iterable", which is
     a poor message for a wrong argument shape.
   - **Read-only attribute message.** Assigning to the read-only `Random.generator` throws "type 'Random' has no
     attribute 'generator'", but the attribute exists. The message should say it is read-only. `verify_random.ki:35`
     passes without looking at the message.
   - **`linspace(0, nan, 3)`** gives `[nan, nan, nan]`. The first element should be `start` (0.0).
   - **Matrix `norm()`** overflows to inf for `[[1e200, 1e200]]` (true value 1.41e200), as `tensor.norm` does. NumPy
     behaves the same, so this is noted, not counted as a bug.

## (b) Wrong or weak existing assertions

- `cov_int_complex.ki:110`: `assert (int.pow(2, 64) == 18446744073709551616.0) == False` asserts bug 1. After the fix
  it should assert True.
- `verify_complex.ki:45`: the label says `"i**2 == -1"`, but the check is `== -c.one or compare(..., abs_tol=1e-12)`.
  The tolerance branch hides bug 8. Use `==` once 8 is fixed. Until then, change the label to "~".
- `verify_complex.ki:48`: `(2)**10 ~ 1024` with `abs_tol = 1e-6` is loose, because the relative error allowed is
  1e-9. Use `==` after fix 8, or `rel_tol = 1e-14`.
- `verify_random.ki:35`: `raises(...)` for a read-only `generator`. It catches the misleading "has no attribute"
  message (see 9). Check the message.
- The many `throws(Function(): return math.factorial(-1))` checks in `spec_math`, `verify_math`, `r6_math`, `r7_math`
  and `r9_math_extra` only ask that something threw. `why.txt` shows they did throw the right message. They are
  low value but not wrong.
- Older FD gradient checks (`r4_tensor`, `r5_tensor`) differentiate only one operand, mostly through a plain `.sum()`.
  That cannot notice a transposed or permuted gradient, and it does not check the broadcast operand or the exponent of
  `**`. They are not wrong, only weak. `tensor_gradients_by_finite_differences.ki` covers this, with a negative
  control.

## (c) Public functions: success / failure / edges

"checked" means a wrong value would be noticed by a test that exists now, including the new ones. "weak" means only
that something happened, or the check is loose.

| Area | Function / operator | Success | Failure | Edges |
|---|---|---|---|---|
| Integer | `+ - * // % divmod` and the comparisons | checked (new `integer_arithmetic_wraps_like_python_mod_2_64`) | checked (div/mod by zero, existing) | checked (MIN // -1, MIN % -1, 2**31/2**32/2**53/2**62 limits) |
| Integer | `**` | checked (new, wrap to e=127) | checked (`0 ** -1`, negative base with a fractional exponent) | checked |
| Float | `% //` | checked (existing spec_float_floor_division) | n/a | gap -> bug 6, pending-fix test |
| Int vs Float | `== <` | checked (existing plus probes: 2**53+1, 2**63 vs MIN) | n/a | checked |
| math | all unary functions | checked (new `math_functions_match_python`, 26 values each) | checked (domain errors) | checked (±0, subnormal, overflow, NaN, inf, int64 limits) |
| math | `log(x, base) pow fmod atan2 hypot copysign` | checked (new) | checked (new) | checked |
| math | `gcd lcm factorial comb perm prod` | checked (existing spec/verify/r6/r8) | checked | checked (INT64_MIN gcd, prod with 0 after overflow: existing r8/r9) |
| int | `+ - * // % / <…` gcd lcm bitlength abs neg | checked (new `int_bigint_matches_python`) | checked (new errors file) | weak: `/` with a zero dividend -> bug 7 |
| int | `**` | checked for exp ≥ 0 | checked | gap -> bug 2 |
| int | `== Float` and hashing | weak (asserts the bug) | n/a | gap -> bug 1 |
| int | `isqrt modpow modinv comb perm factorial fromstring BigInt()` | checked (new errors file plus existing) | checked (every message) | checked (mod ±1, 0**0, base 1/37, Arabic-Indic digit, underscores) |
| int | `isprime isprobableprime isprimeaks randomprime` | checked (strong pseudoprime 3215031751, M127, F-composite) | checked | checked |
| random | Random, seed, randint, randrange, uniform, choice(s), sample, shuffle | checked (existing portable streams, PRNG quality, new errors file) | checked | checked (full int64 range, 2**63 members, a == b) |
| random | gauss, expovariate | checked statistically (random_prng_quality) | checked | weak: mean/variance only for gauss(0,1); mu/sigma scaling is only covered by `gauss(5,0) == 5` |
| random | secure functions | checked (lengths, errors) | checked | checked (0 bytes) |
| statistics | mean, median, mode, multimode, quantiles | checked (existing plus Python values) | checked | checked |
| statistics | variance, pvariance, stdev, pstdev | checked | checked | gap -> bug 3 |
| complex | analytic functions | checked (new `complex_functions_match_cmath`, branch cuts, signed zeros) | checked (singularities) | checked |
| complex | operators, `pow` | checked | checked | weak: integer powers -> bug 8 |
| complex | ComplexMatrix | checked (existing) | checked (new: inverse, trace, compare, `_setstate_`) | checked (Hermitian dot) |
| matrix | all | checked (existing plus new) | checked (every message incl. `rows`/`cols` twice) | checked (0×0, 1e-20 regular, NaN/inf, 2**24 cap) |
| tensor | element-wise `+ - * / % // **`, comparisons, logic | checked (new `tensor_matches_python_model`, 8 broadcast shape pairs each) | checked (new) | checked |
| tensor | reductions (all axes, ddof) | checked (new) | checked (new: empty, ddof) | checked (NaN ordering, empty axis) |
| tensor | shape methods, indexing | checked (new) | checked (new) | checked (0-d, empty, negative indices, `...`, None) |
| tensor | region assignment | checked (existing spec_tensor_assign_overlapping_self) | checked (new) | weak: size-1 broadcast contradicts docs (9) |
| tensor | matmul, dot, tensordot, contract, inner, outer, kron, cross | checked (new) | checked (new) | checked |
| tensor | einsum | checked (new, 14 specs) | checked (new, every message) | gap -> bug 4 |
| tensor | diag, tril, triu, unique, nonzero, searchsorted, concatenate, stack, split, where | checked (new) | checked (new) | searchsorted gap -> bug 5 |
| tensor | det, inv, solve, trace, norm (7 orders) | checked (new, exact Fractions) | checked | checked (0×0, singular, non-finite, 1e-300) |
| tensor | autograd | checked (new: 82 ops, every operand, broadcast operands, exponent of `**`, negative control) | checked (new: seed, non-scalar, complex, nograd misuse) | checked (aliasing `x*x`, `x/x`) |
| tensor | creation, arange, linspace | checked (new) | checked (new) | linspace with NaN noted (9) |

## (d) Paths left untested, and why

- **OS-entropy failures** ("OS secure random source unavailable", stdlib_random.hpp:32/404, stdlib_int.hpp:450).
  They cannot be caused from Kirito without a fault-injection seam; a C++ test would need an injectable source. The
  "NEVER" classification in gaps.txt is accurate.
- **"math function expected 1 argument"** (stdlib_math.hpp:52). It is unreachable, because the signature check reports
  "sqrt() takes at most 1 positional argument(s) but 2 given" first (verified). gaps.txt lists it as NEVER; it should
  be UNREACHABLE.
- **"backward: gradients are Float-only"** (stdlib_tensor.hpp:723). I found no path: a Complex tensor cannot require
  grad, and mixed Float/Complex arithmetic detaches with a warning (verified).
- **"Tensor _setstate_: complex element must be [re, im]"** and **"ComplexMatrix _setstate_: element must be
  [re, im]"**. A malformed element list produced the generic "type 'Integer' is not iterable" in my probe. These need
  a crafted serialized state; I did not get to it.
- **libstdc++ `uniform_real_distribution` returning exactly 1.0** (LWG 2524). It cannot be forced from a seed search
  under the limits.
- **Platform notes for the new goldens.**
  - `math_functions_match_python` and `complex_functions_match_cmath` assume the C library agrees with glibc to 1e-14,
    with the same signed zeros. Windows/mingw libm may differ at extremes such as lgamma, erfc and tgamma near
    overflow. If so, widen the tolerance for those rows.
  - `numeric_modules_errors_and_edges` has `matrix.zeros(9223372036854775807, 2)`. On 32-bit this might report a
    size-conversion message instead of "Matrix too large". Not verified, because 32-bit could not be run here.
  - The einsum overflow case overflows on 32-bit as well, with the same message.
- **Statistical quality of `gauss` with mu ≠ 0 and sigma ≠ 1**, and of `expovariate` for lambd ≠ 1. Not added, because
  the existing test structure covers the kernel and the scaling is one line.
