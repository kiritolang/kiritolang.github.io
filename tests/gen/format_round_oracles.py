# Usage: python3 tests/gen/format_round_oracles.py tests/scripts   (regenerates format_float_digits_match_python and
# round_ndigits_matches_x87_model there; deterministic)
# Generates tests/scripts/format_float_digits_match_python.ki/.expected and round_ndigits_matches_x87_model.ki/.expected
import random, math, sys
from fractions import Fraction as F
OUT = sys.argv[1]
rng = random.Random(20261221)

def lit(x):
    if math.isinf(x): return 'Float("inf")' if x > 0 else '-Float("inf")'
    if math.isnan(x): return 'Float("nan")'
    r = repr(x)
    return r if x >= 0 or r.startswith('-') else r

def anyfloat():
    r = rng.random()
    if r < 0.15: return rng.choice([0.0, -0.0, 0.5, 1.5, 2.5, -2.5, 2.675, 1.005, 0.125, 0.375, 1e300, -1e-300, 5e-324, 1.7976931348623157e308, 2.2250738585072014e-308, 123456.789, 999999.5, 9.9999995, 0.1, 1e16, 1e22, 1e23, 12345.5, 0.05, 0.0001, 99.995, math.inf, -math.inf, math.nan])
    if r < 0.45: return rng.randint(-10**6, 10**6) / rng.choice([1, 2, 4, 8, 10, 100, 1000, 16, 1024])
    if r < 0.8: return (rng.random() - 0.5) * 10.0 ** rng.randint(-30, 30)
    return (rng.random() - 0.5) * 10.0 ** rng.randint(-320, 307)

def floatspec():
    s = ''
    if rng.random() < 0.3: s += rng.choice(['*', ' ', 'x', '']) + rng.choice('<>^=')
    if rng.random() < 0.3: s += rng.choice('+- ')
    if s == '' and rng.random() < 0.25: s += '0'
    if rng.random() < 0.5: s += str(rng.randint(1, 30))
    if rng.random() < 0.25: s += ','
    if rng.random() < 0.7: s += '.' + str(rng.choice([0, 1, 2, 3, 5, 6, 10, 17, 20, 40, 60]))
    return s + rng.choice('feg%')

def intspec():
    s = ''
    if rng.random() < 0.3: s += rng.choice(['*', ' ', 'x', '']) + rng.choice('<>^=')
    if rng.random() < 0.3: s += rng.choice('+- ')
    t = rng.choice(['d', 'b', 'o', 'x', 'X', ''])
    if t in 'boxX' and t and rng.random() < 0.4: s += '#'
    if 'x' not in s[:1] and rng.random() < 0.25 and not any(c in s for c in '<>^='): s += '0'
    if rng.random() < 0.5: s += str(rng.randint(1, 30))
    if t in ('d', '') and rng.random() < 0.3: s += ','
    return s + t

cases = []
for i in range(500):
    x = anyfloat()
    spec = floatspec()
    cases.append((lit(x), spec, format(x, spec)))
# Exact digits far below the shortest repr.
for x in [5e-324, 2.2250738585072014e-308, 0.1, 1/3, 1e-300, 1.7976931348623157e308, 2.0**-1074 * 3, 123.456]:
    for spec in ['.60f', '.40e', '.30g', '.17g', '.0e', '.330f']:
        cases.append((lit(x), spec, format(x, spec)))
for i in range(250):
    v = rng.choice([0, 1, -1, 7, 255, -255, 1234567, -2**63, 2**63 - 1, rng.randint(-10**12, 10**12)])
    spec = intspec()
    cases.append((str(v) if v != -2**63 else '-9223372036854775807 - 1', spec, format(v, spec)))

with open(OUT + '/format_float_digits_match_python.ki', 'w') as f:
    f.write('# format() on 556 seeded Floats and 250 Integers, the expected texts from CPython\'s format() with the same spec\n'
            '# (the spec features where the two languages agree: fill, align, sign, zero padding, width, grouping,\n'
            '# precision, types f e g % d b o x X and #). The Floats include subnormals, the largest Float, halfway cases\n'
            '# and precisions far past the shortest repr: every digit is the exact binary value rounded half to even.\n'
            'var io = import("io")\n'
            'var CASES = [\n')
    for x, spec, _ in cases:
        f.write('    [%s, "%s"],\n' % (x, spec))
    f.write(']\nfor case in CASES:\n    io.print(format(case[0], case[1]))\n')
with open(OUT + '/format_float_digits_match_python.expected', 'w') as f:
    for _, _, out in cases:
        f.write(out + '\n')

# ---- round(x, n): the x87 model ----
def round_bits(q, bits):  # Fraction q > 0 -> nearest with `bits` significant bits, half even
    e = q.numerator.bit_length() - q.denominator.bit_length()
    if F(2) ** e > q: e -= 1
    while F(2) ** (e + 1) <= q: e += 1
    scale = F(2) ** (e - bits + 1)
    m = q / scale
    fl = m.numerator // m.denominator
    rest = m - fl
    if rest > F(1, 2) or (rest == F(1, 2) and fl % 2 == 1): fl += 1
    return fl * scale
def ext(q):
    if q == 0: return q
    return round_bits(q, 64) if q > 0 else -round_bits(-q, 64)
def powl10(k):
    if k >= 0: return ext(F(10) ** k)
    if k >= -3:
        x = ext(F(1, 10)); res = F(1); base = x; left = -k
        while left:
            if left & 1: res = ext(res * base)
            base = ext(base * base); left >>= 1
        return res
    return ext(F(1, 10 ** -k))
def roundl(q):  # half away from zero
    a = abs(q); fl = a.numerator // a.denominator
    if a - fl >= F(1, 2): fl += 1
    return fl if q >= 0 else -fl
def x87(x, nd):
    if nd > 323: return float(x)
    if nd < -323: return math.copysign(0.0, x)
    if x == 0 or math.isinf(x): return x
    f = powl10(nd)
    r = roundl(ext(F(x) * f))
    if r == 0: return math.copysign(0.0, x)
    q = ext(F(r) / f)
    try:
        return float(q)   # Fraction -> float rounds half even, subnormals included
    except OverflowError:
        return math.inf if q > 0 else -math.inf
def msvc(x, nd):
    if nd > 323: return float(x)
    if nd < -323: return math.copysign(0.0, x)
    if nd >= 0: return float('%.*f' % (nd, x))
    f = 10.0 ** nd; s = x * f
    r = math.floor(s + 0.5) if s >= 0 else math.ceil(s - 0.5)
    try:
        return r / f
    except OverflowError:
        return math.inf if r > 0 else -math.inf
rcases = []
for x, nd in [(2.675, 2), (1.005, 2), (0.125, 2), (2.5, 0), (-2.5, 0), (-0.3, 0), (123.456, -1), (1e300, -308),
              (1.7976931348623157e308, -308), (5.0, 400), (-5.0, -400), (1e-322, 323), (0.5, 0), (1234.5, -1)]:
    rcases.append((x, nd))
while len(rcases) < 400:
    x = anyfloat()
    if math.isnan(x): continue
    nd = rng.choice(list(range(-3, 28)) + [324, 400, -324, -400])
    if rng.random() < 0.3: x = round(x * 10 ** nd) / 10 ** nd + rng.choice([0, 0.5, -0.5]) / 10 ** nd if abs(x) < 1e15 and 0 <= nd <= 15 else x
    rcases.append((x, nd))
kept = [(x, nd, x87(x, nd)) for x, nd in rcases if not math.isnan(x)]
kept = [(x, nd, y) for x, nd, y in kept if (math.isinf(y) and math.isinf(msvc(x, nd))) or repr(y) == repr(msvc(x, nd))]
with open(OUT + '/round_ndigits_matches_x87_model.ki', 'w') as f:
    f.write('# round(x, ndigits) on %d seeded cases: halfway cases, scaled values that land near a half, subnormals,\n'
            '# the largest Float and ndigits past the long double\'s reach. The expected Floats come from an exact model\n'
            '# in Python fractions of what the native code computes: roundl(x * 10**n) / 10**n with each step rounded to\n'
            '# a 64-bit mantissa (10**n squared from 1/10 for n of -1 to -3, as glibc\'s powl does), then to a Float. Only\n'
            '# cases where that agrees with the platforms without a long double (printf then strtod) are kept. Each result\n'
            '# is printed with 17 significant digits, which tell every Float apart.\n'
            'var io = import("io")\nvar CASES = [\n' % len(kept))
    for x, nd, _ in kept:
        f.write('    [%s, %d],\n' % (lit(x), nd))
    f.write(']\nfor case in CASES:\n    io.print(format(round(case[0], case[1]), ".17g"))\n')
with open(OUT + '/round_ndigits_matches_x87_model.expected', 'w') as f:
    for _, _, y in kept:
        f.write(format(y, '.17g') + '\n')
print(len(cases), len(kept))
