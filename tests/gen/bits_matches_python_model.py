#!/usr/bin/env python3
"""Write tests/scripts/bits_matches_python_model.expected: replay the MINSTD random stream of
bits_matches_python_model.ki and compute every operation with exact Python integers modulo 2**width.

Usage: python3 tests/gen/bits_matches_python_model.py   (deterministic)"""
import os

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "scripts", "bits_matches_python_model.expected")
WIDTHS = [1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 127, 128, 129, 200, 256, 1000]


class Rng:
    def __init__(self):
        self.state = 20261221

    def __call__(self, n):
        self.state = self.state * 48271 % 2147483647
        return self.state % n


class T:
    def __init__(self, w, s):
        self.w, self.s, self.mask = w, s, (1 << w) - 1
        self.lo = -(1 << (w - 1)) if s else 0
        self.hi = (1 << (w - 1)) - 1 if s else self.mask

    name = property(lambda t: ("i" if t.s else "u") + str(t.w))

    def val(self, p):
        return p - (1 << self.w) if self.s and p >> (self.w - 1) else p

    def hexs(self, p):
        return format(p & self.mask, "x").zfill((self.w + 3) // 4)


def operand(rnd, t):
    r = rnd(8)
    if r == 0: return 0
    if r == 1: return 1
    if r == 2: return t.mask
    if r == 3: return t.lo & t.mask
    return int("".join("0123456789abcdef"[rnd(16)] for _ in range((t.w + 3) // 4)), 16) & t.mask


def rot(t, p, n):
    n %= t.w
    return p if n == 0 else ((p << n) | (p >> (t.w - n))) & t.mask


def apply(rnd, op, t, a, b, n):
    va, vb = t.val(a), t.val(b)
    if op == 0: return t.hexs(a + b)
    if op == 1: return t.hexs(a - b)
    if op == 2: return t.hexs(a * b)
    if op in (3, 4):
        if vb == 0: return "!bits: division by zero"
        return t.hexs(va // vb if op == 3 else va % vb)
    if op == 5: return t.hexs(-a)
    if op == 6: return t.hexs(a & b)
    if op == 7: return t.hexs(a | b)
    if op == 8: return t.hexs(a ^ b)
    if op == 9: return t.hexs(~a)
    if op == 10: return t.hexs(0 if n >= t.w else a << n)
    if op == 11: return t.hexs(va >> n if t.s else (0 if n >= t.w else a >> n))
    if op == 12: return t.hexs(rot(t, a, n))
    if op == 13: return t.hexs(rot(t, a, t.w - n % t.w))
    if op == 14: return t.hexs(pow(a, n, 1 << t.w))
    if op == 15:
        u = T(WIDTHS[rnd(len(WIDTHS))], rnd(2) == 1)
        return u.hexs(va if t.s else a)
    if op == 16:
        ctz = t.w if a == 0 else (a & -a).bit_length() - 1
        return "%d %d %d" % (bin(a).count("1"), t.w - a.bit_length(), ctz)
    if op == 17: return "%s %s %s" % (va < vb, va == vb, va >= vb)
    if op == 18:
        size = (t.w + 7) // 8
        return (va % (1 << (8 * size))).to_bytes(size, "big" if n % 2 else "little").hex() + " True"
    if not (t.lo <= n <= t.hi):
        lo, hi = (str(t.lo), str(t.hi)) if t.w <= 64 else \
            (("-2**%d" % (t.w - 1)) if t.s else "0", "2**%d - 1" % (t.w - 1 if t.s else t.w))
        return "!bits: %d is out of the range of %s (%s to %s); use %s.wrap(%d)" % (n, t.name, lo, hi, t.name, n)
    return "%d %s" % (va, t.hexs(a + n))


def main():
    rnd, digest, out = Rng(), 0, []
    for i in range(20000):
        w = WIDTHS[rnd(len(WIDTHS))]
        t = T(w, rnd(2) == 1)
        a, b = operand(rnd, t), operand(rnd, t)
        op = rnd(20)
        n = rnd(w + 3)
        res = apply(rnd, op, t, a, b, n)
        for ch in res:
            digest = (digest * 31 + ord(ch)) % 2147483647
        if i % 500 == 0:
            out.append("%d %s %d %s" % (i, t.name, op, res))
    out.append("digest %d" % digest)
    with open(OUT, "w") as fh:
        fh.write("\n".join(out) + "\n")


if __name__ == "__main__":
    main()
