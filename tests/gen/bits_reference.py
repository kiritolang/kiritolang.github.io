#!/usr/bin/env python3
"""Generate tests/scripts/bits_reference.ki and its .expected: every operation and method of the `bits` module on
13 kinds x edge and seeded random values, with the expected output computed independently by a Python model of
two's-complement arithmetic modulo 2**width (Python integers are exact and unbounded).

Usage: python3 tests/gen/bits_reference.py   (writes both files next to the other goldens; deterministic)"""
import os, random, sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "scripts", "bits_reference")
KINDS = [(1, False), (7, False), (8, False), (8, True), (32, False), (32, True), (63, False), (64, False),
         (64, True), (65, False), (128, False), (128, True), (4096, False)]
PRESETS = {(8, False): "u8", (16, False): "u16", (32, False): "u32", (64, False): "u64", (128, False): "u128",
           (8, True): "i8", (16, True): "i16", (32, True): "i32", (64, True): "i64", (128, True): "i128"}
EXPS = [0, 1, 2, 3, 63, 1000]
INT64 = (-2**63, 2**63 - 1)


class K:
    def __init__(self, w, s):
        self.w, self.s, self.mask = w, s, (1 << w) - 1

    name = property(lambda k: ("i" if k.s else "u") + str(k.w))
    size = property(lambda k: (k.w + 7) // 8)
    lo = property(lambda k: -(1 << (k.w - 1)) if k.s else 0)
    hi = property(lambda k: (1 << (k.w - 1)) - 1 if k.s else k.mask)

    def val(self, p):
        return p - (1 << self.w) if self.s and p >> (self.w - 1) else p

    def pat(self, v):
        return v & self.mask

    def hexs(self, p):
        return format(p, "x").zfill((self.w + 3) // 4)

    def ref(self):
        return "bits." + PRESETS[(self.w, self.s)] if (self.w, self.s) in PRESETS else \
            "bits.Bits(%d%s)" % (self.w, ", signed = True" if self.s else "")


def values(k, rng):
    cands = [0, 1, k.mask, k.pat(k.lo), k.pat(k.hi)]
    cands += [rng.getrandbits(k.w), rng.getrandbits(k.w)] if k.w <= 128 else [rng.getrandbits(k.w)]
    if k.w > 128:
        cands = [0, 1, k.mask, cands[-1]]
    out = []
    for c in cands:
        if c not in out:
            out.append(c)
    return out


def shown(x):
    return x if isinstance(x, str) else ("True" if x is True else "False" if x is False else str(x))


def shift_left(k, p, n):
    return 0 if n >= k.w else (p << n) & k.mask


def shift_right(k, p, n):
    if not k.s:
        return 0 if n >= k.w else p >> n
    return k.pat(k.val(p) >> min(n, k.w))


def rot(k, p, n):
    n %= k.w
    return p if n == 0 else ((p << n) | (p >> (k.w - n))) & k.mask


def to_bytes(k, p, order):
    full = k.val(p) % (1 << (8 * k.size))
    return full.to_bytes(k.size, order).hex()


def cast(k, p, t):
    return t.pat(k.val(p)) if k.s else t.pat(p)


def float_of(v):
    return float(str(v))


def int_equals_float(v, f):     # Kirito: an integral Float within int64 equals the exact integer
    return f not in (float("inf"), float("-inf")) and f == int(f) and -2.0**63 <= f < 2.0**63 and int(f) == v


def toint(v):
    return str(v) if INT64[0] <= v <= INT64[1] else "!toint: %d does not fit in an Integer; use tobig()" % v


def main():
    rng = random.Random(20261221)
    kinds = [K(w, s) for w, s in KINDS]
    table = [(k, values(k, rng)) for k in kinds]
    exp = []
    for k, vs in table:
        exp.append("kind %s %d %s %d %d %d %s" % (k.name, k.w, shown(k.s), k.size, k.lo, k.hi, k.name))
        counts = [0, 1, k.w - 1, k.w, k.w + 1, 2**62]
        for p in vs:
            v = k.val(p)
            ctz = k.w if p == 0 else (p & -p).bit_length() - 1
            exp.append(" ".join(map(shown, ["v", k.hexs(p), v, format(p, "b").zfill(k.w), bin(p).count("1"),
                                            k.w - p.bit_length(), ctz, toint(v), v, to_bytes(k, p, "little"),
                                            to_bytes(k, p, "big"), k.hexs(k.pat(-p)), k.hexs(~p & k.mask),
                                            p != 0, True])))
            for n in counts:
                exp.append(" ".join(["s", str(n), k.hexs(shift_left(k, p, n)), k.hexs(shift_right(k, p, n)),
                                     k.hexs(rot(k, p, n)), k.hexs(rot(k, p, k.w - n % k.w))]))
            for e in EXPS:
                exp.append("p %d %s" % (e, k.hexs(pow(p, e, 1 << k.w))))
            for t in kinds:
                exp.append("c %s %s" % (t.name, t.hexs(cast(k, p, t))))
            f = float_of(v) if k.w <= 128 else 1e300
            fits = INT64[0] <= v <= INT64[1]
            exp.append(" ".join(map(shown, ["x", (v == v) if fits else "!toint: %d does not fit in an Integer; use tobig()" % v,
                                            True, True, int_equals_float(v, f), v < f, v > f,
                                            int_equals_float(v, f), "k", True, False])))
            for q in vs:
                b = k.val(q)
                row = ["b", k.hexs((p + q) & k.mask), k.hexs((p - q) & k.mask), k.hexs((p * q) & k.mask)]
                row += [k.hexs(k.pat(v // b)), k.hexs(k.pat(v % b))] if b else ["!bits: division by zero"] * 2
                row += [k.hexs(p & q), k.hexs(p | q), k.hexs(p ^ q), v < b, v <= b, v > b, v >= b, v == b, v != b]
                exp.append(" ".join(map(shown, row)))
    lines = ['# GENERATED by tests/gen/bits_reference.py from a Python model of two\'s-complement arithmetic modulo',
             '# 2**width; do not edit by hand. Regenerate: python3 tests/gen/bits_reference.py',
             'var io = import("io")', 'var bits = import("bits")',
             'var show = Function(f):', '    try:', '        var v = f()', '        if type(v) == "Bits":',
             '            return v.hex()', '        return String(v)', '    catch String as e:', '        return "!" + e',
             'var truth = Function(x):', '    if x:', '        return True', '    return False',
             'var kinds = [']
    for k, vs in table:
        lines.append('    [%s, [%s]],' % (k.ref(), ", ".join('"%s"' % k.hexs(p) for p in vs)))
    lines += [']', 'var alltypes = []', 'for entry in kinds:', '    alltypes.append(entry[0])',
              'var exps = [%s]' % ", ".join(map(str, EXPS)), 'for entry in kinds:', '    var T = entry[0]',
              '    io.print("kind", T, T.width, T.signed, T.size, T.min, T.max, T.name)',
              '    var counts = [0, 1, T.width - 1, T.width, T.width + 1, 4611686018427387904]',
              '    var vals = []', '    for h in entry[1]:', '        vals.append(T.fromhex(h))',
              '    for a in vals:',
              '        io.print("v", a.hex(), a, a.bin(), bits.popcount(a), bits.clz(a), bits.ctz(a),'
              ' show(Function(): return a.toint()), a.tobig(), a.tobytes().hex(), a.tobytes("big").hex(), (-a).hex(),'
              ' bits.bitnot(a).hex(), truth(a), T.frombytes(a.tobytes("big"), "big") == a)',
              '        for n in counts:',
              '            io.print("s", n, bits.shl(a, n).hex(), bits.shr(a, n).hex(), bits.rotl(a, n).hex(),'
              ' bits.rotr(a, n).hex())',
              '        for e in exps:', '            io.print("p", e, (a ** e).hex())',
              '        for t in alltypes:', '            io.print("c", t, a.cast(t).hex())',
              '        var f = 1e300',
              '        if T.width <= 128:',
              '            f = Float(String(a))', '        var d = {}', '        d[a] = "k"',
              '        io.print("x", show(Function(): return a == a.toint()), a == a.tobig(), a.tobig() == a, a == f,'
              ' a < f, a > f, f == a, d[a.tobig()], a.tobig() in Set([a]), a == True)',
              '        for b in vals:',
              '            io.print("b", (a + b).hex(), (a - b).hex(), (a * b).hex(), show(Function(): return a // b),'
              ' show(Function(): return a % b), bits.bitand(a, b).hex(), bits.bitor(a, b).hex(),'
              ' bits.bitxor(a, b).hex(), a < b, a <= b, a > b, a >= b, a == b, a != b)', '']
    with open(OUT + ".ki", "w") as fh:
        fh.write("\n".join(lines))
    with open(OUT + ".expected", "w") as fh:
        fh.write("\n".join(exp) + "\n")


if __name__ == "__main__":
    sys.exit(main())
