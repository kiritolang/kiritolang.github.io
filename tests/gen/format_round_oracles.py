# Usage: python3 tests/gen/format_round_oracles.py tests/scripts   (regenerates format_float_digits_match_python and
# round_ndigits_is_the_exact_decimal_rounding there; deterministic)
# Generates tests/scripts/format_float_digits_match_python.ki/.expected and
# round_ndigits_is_the_exact_decimal_rounding.ki/.expected
import hashlib, random, math, sys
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

# ---- round(x, n): the exact model ----
# round(x, n) is the Float nearest to the exact decimal rounding, half away from zero, of the exact binary value of x.
def exact_round(x, n):
    if math.isnan(x) or math.isinf(x) or x == 0: return x
    scaled = F(x) * F(10) ** n
    whole = abs(scaled.numerator) // scaled.denominator
    if abs(scaled) - whole >= F(1, 2): whole += 1
    if whole == 0: return math.copysign(0.0, x)
    try:
        y = float(F(whole) / F(10) ** n)   # Fraction -> float is correctly rounded, half to even, subnormals included
    except OverflowError:
        y = math.inf
    return math.copysign(y, x)
NDIGITS = range(-330, 331)
SAMPLES = [-1, 0, 1, 2, 17]
values = [2.675, 1.005, 0.125, 2.5, -2.5, 0.5, -0.5, 0.49999999999999994, 1234.5, 999999.5, 0.045, 99.995, 123.456,
          -0.3, 0.0, -0.0, 5e-324, -1e-310, 2.2250738585072014e-308, 1.7976931348623157e308, -1.7976931348623157e308,
          1e16, 1e22, 1e23, 9007199254740993.0, math.inf, -math.inf, math.nan]
while len(values) < 40:
    x = anyfloat()
    if rng.random() < 0.5 and abs(x) < 1e15:   # a value whose decimal expansion ends in 5 at some place
        k = rng.randint(0, 12)
        x = (round(x * 10 ** k) + 0.5) / 10 ** k
    values.append(x)
def line(x):
    results = [format(exact_round(x, n), '.17g') for n in NDIGITS]
    digest = hashlib.sha256('\n'.join(results).encode()).hexdigest()
    return ' '.join([format(x, '.17g'), str(len(set(results))), digest] + [results[n - NDIGITS[0]] for n in SAMPLES])
with open(OUT + '/round_ndigits_is_the_exact_decimal_rounding.ki', 'w') as f:
    f.write('# round(x, ndigits) is the Float nearest to the exact decimal rounding, half away from zero, of the exact binary\n'
            '# value of x, on every platform. It was roundl(x * 10**n) / 10**n in long double (a C-library powl one ulp off\n'
            '# for some n, and printf then strtod where there is no long double). For each of %d seeded values (halfway\n'
            '# cases, values ending in 5 at some decimal place, subnormals, the largest Float, -0.0, infinities, NaN) every\n'
            '# ndigits from -330 to 330 is rounded. A line holds x, the number of different results, the SHA-256 of the\n'
            '# results (each printed with 17 significant digits, one per line), and the results for ndigits %s. The\n'
            '# expected lines come from an exact model in Python fractions (tests/gen/format_round_oracles.py).\n'
            'var io = import("io")\nvar hash = import("hash")\nvar VALUES = [\n' % (len(values), ', '.join(map(str, SAMPLES))))
    for x in values:
        f.write('    %s,\n' % lit(x))
    f.write(']\nvar SAMPLES = [%s]\n' % ', '.join(map(str, SAMPLES)))
    f.write('for x in VALUES:\n'
            '    var results = []\n'
            '    for n in range(%d, %d):\n'
            '        results.append(format(round(x, n), ".17g"))\n'
            '    var fields = [format(x, ".17g"), String(len(Set(results))), hash.sha256("\\n".join(results))]\n'
            '    for n in SAMPLES:\n'
            '        fields.append(results[n - (%d)])\n'
            '    io.print(" ".join(fields))\n' % (NDIGITS[0], NDIGITS[-1] + 1, NDIGITS[0]))
with open(OUT + '/round_ndigits_is_the_exact_decimal_rounding.expected', 'w') as f:
    for x in values:
        f.write(line(x) + '\n')
print(len(cases), len(values))
