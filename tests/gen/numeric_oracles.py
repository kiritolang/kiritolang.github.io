# Usage: python3 tests/gen/numeric_oracles.py tests/scripts   (writes bigint_equals_integral_float_seeded,
# bigint_reciprocal_and_ratio_match_fraction and statistics_variance_scales_huge_values; deterministic)
# Generates oracle-backed goldens: expected values come from Python's exact arithmetic, never from ki.
import random, math, sys
from fractions import Fraction
out = sys.argv[1]
def g17(x): return '%.17g' % x
def w(name, ki, exp):
    open(f"{out}/{name}.ki", "w").write(ki); open(f"{out}/{name}.expected", "w").write(exp)

# 1. BigInt <-> integral Float beyond int64: equality and hashing, seeded.
rng = random.Random(20261221)
cases = []
for _ in range(60):
    f = math.ldexp(rng.getrandbits(53) | (1 << 52), rng.randint(11, 970)) * rng.choice([1, -1])
    cases.append((repr(f), str(int(f))))
cases += [(repr(2.0**63), str(2**63)), (repr(-2.0**63), str(-2**63)), (repr(2.0**64), str(2**64)),
          (repr(1.7976931348623157e308), str(int(1.7976931348623157e308))), (repr(-2.0**1023), str(-2**1023))]
lines = ",\n    ".join(f'[{f}, "{s}"]' for f, s in cases)
ki = f'''# A BigInt equals, and hashes like, a Float of exactly the same integer value, also beyond the int64 range;
# its neighbours do not. The pairs are Python's int(f) for seeded random Floats of magnitude 2**63 to 2**1023
# (and the boundaries): an independent exact oracle.
var io = import("io")
var int = import("int")
var math = import("math")
var pairs = [
    {lines}]
var equal = 0
var hashed = 0
var neighbours = 0
for pair in pairs:
    var f = pair[0]
    var b = int.fromstring(pair[1])
    if b == f and f == b and not (b != f):
        equal = equal + 1
    if {{f: "f"}}.get(b, "") == "f" and {{b: "b"}}.get(f, "") == "b" and len(Set([f, b])) == 1:
        hashed = hashed + 1
    if b + 1 != f and b - 1 != f and f != b + 1:
        neighbours = neighbours + 1
io.print(len(pairs), equal, hashed, neighbours)
# Not integers, or not numbers at all: never equal.
io.print(int.big(0) == 0.5, int.big(1) == 1.0000000000000002, int.pow(2, 1024) == math.inf, int.big(0) == -0.0)
io.print(int.pow(2, 1024) == 1.7976931348623157e308, int.pow(2, 1023) == 2.0 ** 1023)
'''
n = len(cases)
w("bigint_equals_integral_float_seeded", ki, f"{n} {n} {n} {n}\nFalse False False True\nFalse True\n")

# 2. 1 / base**e and BigInt / BigInt against float(Fraction): correctly rounded, also subnormal.
rng = random.Random(1221)
pw = [(3, 539), (3, 677), (3, 678), (-3, 677), (-3, 678), (2, 1074), (2, 1075), (4, 537), (4, 538), (-2, 1073),
      (5, 462), (5, 463), (7, 382), (10, 323), (10, 324), (int("9" * 40), 8), (2**64 + 1, 16), (-(2**61 - 1), 17)]
for _ in range(40):
    b = rng.randint(2, 10**rng.randint(1, 30)) * rng.choice([1, -1])
    top = int(1100 / math.log2(abs(b)))
    pw.append((b, rng.randint(1, top)))
def recip(b, e):
    v = Fraction(1, b**e)
    try: return float(v)
    except OverflowError: return math.inf
rows = ",\n    ".join(f'[int.fromstring("{b}"), {e}]' for b, e in pw)
div = []
for _ in range(30):
    x = rng.randint(1, 10**rng.randint(1, 40)) * rng.choice([1, -1])
    y = x * 0 + rng.randint(1, 10**rng.randint(300, 340)) * rng.choice([1, -1])
    div.append((x, y))
div += [(1, 3**678), (-7, 3**677), (2**1100 + 1, 2**2174)]
# Just above a tie between two subnormals: rounding to 53 bits first would make it an exact tie (to even).
div += [(5 * 2**125 + 1, 2**1200), (-(5 * 2**125 + 1), 2**1200), (9 * 2**200 + 1, 2**1275), (9 * 2**200 - 1, 2**1275)]
drows = ",\n    ".join(f'[int.fromstring("{x}"), int.fromstring("{y}")]' for x, y in div)
ki = f'''# BigInt ** -e and BigInt / BigInt are correctly rounded Floats, down to the subnormals and their underflow
# to a signed zero. Expected: Python float(Fraction(...)) for fixed boundary cases and seeded random ones.
var io = import("io")
var int = import("int")
var powers = [
    {rows}]
for row in powers:
    io.print(format(row[0] ** (0 - row[1]), ".17g"))
var quotients = [
    {drows}]
for row in quotients:
    io.print(format(row[0] / row[1], ".17g"))
# (+-1) ** -e for any size of e, and an exponent beyond the int64 range
io.print(int.big(-1) ** int.fromstring("-100000000000000000000001"), int.big(1) ** int.fromstring("-100000000000000000000000"))
io.print(int.big(2) ** int.fromstring("-100000000000000000000000"), int.big(-2) ** int.fromstring("-100000000000000000000001"))
try:
    io.print(int.big(0) ** -1)
catch as e:
    io.print(e)
'''
exp = "".join(g17(recip(b, e)) + "\n" for b, e in pw) + "".join(g17(float(Fraction(x, y))) + "\n" for x, y in div)
exp += "-1.0 1.0\n0.0 -0.0\nzero cannot be raised to a negative power\n"
w("bigint_reciprocal_and_ratio_match_fraction", ki, exp)

# 3. statistics with huge values: Python statistics as oracle where its result is finite.
import statistics as st
data = [[1e150, 3e150], [5, 7, 1e130], [-1e200, 1e200, 3e199], [1e121, 1e121, 2e121], [2**62, 2**62 + 2],
        [1.0, 2.0, 3.0, 4.0], [1e300, 1e300], [-1e154, 1e154]]
rows = []
for d in data:
    rows.append(f"{d!r}".replace("e+", "e"))
def r(x): return repr(x)
exp = ""
ki_rows = ",\n    ".join("[" + ", ".join(repr(v) for v in d) + "]" for d in data)
for d in data:
    vals = []
    for fn in (st.variance, st.pvariance, st.stdev, st.pstdev):
        try: vals.append(fn(d))
        except OverflowError: vals.append(math.inf)
    exp += " ".join("True" for _ in vals) + "\n"
expect_rows = []
for d in data:
    vals = []
    for fn in (st.variance, st.pvariance, st.stdev, st.pstdev):
        try: vals.append(float(fn(d)))
        except OverflowError: vals.append(math.inf)
    # docs: the square root of a variance beyond the largest Float is inf (Python takes the exact root)
    if vals[0] == math.inf: vals[2] = math.inf
    if vals[1] == math.inf: vals[3] = math.inf
    expect_rows.append("[" + ", ".join("math.inf" if v == math.inf else repr(v) for v in vals) + "]")
erows = ",\n    ".join(expect_rows)
ki = f'''# The variance family scales data beyond 2**400 by a power of two, so a finite variance of huge values stays
# finite and a variance beyond the largest Float is inf; ordinary data gives the same results as before.
# Expected: Python's statistics module (exact), with inf where its exact result does not fit a Float. The
# square roots follow the docs: the root of an inf variance is inf, so stdev([-1e154, 1e154]) is inf.
var io = import("io")
var math = import("math")
var st = import("statistics")
var data = [
    {ki_rows}]
var want = [
    {erows}]
var close = Function(got, expected) -> Bool:
    if math.isinf(expected):
        return got == expected
    return got.compare(expected, rel_tol = 4e-16)
for i in range(len(data)):
    var d = data[i]
    var w = want[i]
    io.print(close(st.variance(d), w[0]), close(st.pvariance(d), w[1]), close(st.stdev(d), w[2]), close(st.pstdev(d), w[3]))
'''
# stdev of [-1e154, 1e154]: Python gives sqrt(2e308) finite; the docs say the root of an inf variance is inf.
w("statistics_variance_scales_huge_values", ki, exp)
print("generated")
