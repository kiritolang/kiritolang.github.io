#!/usr/bin/env python3
"""Generate tests/scripts/time_make_carries_and_limits.expected (all but its last seven lines, the limits).

The .ki holds the cases: [year, month, day, hour, minute, second] lists, each part possibly outside its range.
time.make carries an out-of-range part into the larger ones; this model does the same with Python's datetime,
an independent implementation: the month is folded into the year, then the day, hour, minute and second are added
as a timedelta to the first of that month. It prints what the .ki prints for each case: the ISO text, the epoch
seconds, the weekday (0 = Sunday) and the day of the year.

Usage: time_make_carries.py [--check]   (--check: exit 1 if the committed .expected disagrees)
"""
import ast
import datetime
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
KI = os.path.join(HERE, "..", "scripts", "time_make_carries_and_limits.ki")
EXPECTED = KI[:-3] + ".expected"
EPOCH = datetime.datetime(1970, 1, 1)


def cases():
    match = re.search(r"^var cases = (\[.*\])$", open(KI, encoding="utf-8").read(), re.M)
    if not match:
        sys.exit("time_make_carries.py: no `var cases = [...]` line in " + KI)
    return ast.literal_eval(match.group(1))


def line(case):
    y, mo, d, h, mi, s = (case + [0, 0, 0])[:6]
    y, mo = y + (mo - 1) // 12, (mo - 1) % 12 + 1
    t = datetime.datetime(y, mo, 1) + datetime.timedelta(days=d - 1, hours=h, minutes=mi, seconds=s)
    stamp = (t - EPOCH) // datetime.timedelta(seconds=1)
    iso = "%04d-%02d-%02dT%02d:%02d:%02d" % (t.year, t.month, t.day, t.hour, t.minute, t.second)
    return "%s %d %d %d" % (iso, stamp, t.isoweekday() % 7, t.timetuple().tm_yday)


def main():
    want = [line(c) for c in cases()]
    have = open(EXPECTED, encoding="utf-8").read().split("\n")
    if "--check" in sys.argv[1:]:
        if have[:len(want)] != want:
            bad = next(i for i, (a, b) in enumerate(zip(have, want)) if a != b) if len(have) >= len(want) else len(have)
            sys.exit("time_make_carries.py: line %d of the .expected disagrees with the model" % (bad + 1))
        print("time_make_carries.py: %d cases agree" % len(want))
        return
    open(EXPECTED, "w", encoding="utf-8").write("\n".join(want + have[len(want):]))


if __name__ == "__main__":
    main()
