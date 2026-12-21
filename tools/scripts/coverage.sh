#!/usr/bin/env bash
# coverage.sh — which interpreter lines does the .ki test suite never execute?
#
# Builds `ki` with gcov instrumentation (CMake preset `coverage`, into build-cov/), runs the golden scripts and
# the error cases through CTest (the same runners, sidecars and TLS lists as the gate), then lists every line of
# src/kirito/*.hpp and main.cpp that no test reached. Each such line needs a test, or a recorded reason why no
# program can reach it (the audit record). The C++ unit tests are left out on purpose: the question is what a
# Kirito program can exercise. Blind spots: an inline function that nothing in `ki` calls is never compiled, so gcov
# does not see it at all (it is neither counted nor listed); and the child side of a fork (before its exec) runs in a
# process that never writes counters, so it is always listed. sys.exit ends with std::_Exit, which skips gcov's
# atexit dump; the preset defines KIRITO_GCOV_DUMP so that it writes the counters first. A template is listed once per
# instantiation, so a line can appear several times.
#
# Usage: tools/scripts/coverage.sh [--jobs N] [--list FILE]
#   --jobs N    tests run in parallel (default: 4; the build itself is one translation unit)
#   --list FILE where to write the never-executed lines (default: build-cov/never-executed.txt)
# Exit status: 0 when the suite passed and the report was written; 1 on a failing test or tool error; 2 on bad
# usage or a misconfigured environment.
set -euo pipefail

usage() { sed -n '2,/^set -euo/p' "$0" | grep '^#' | cut -c3-; }
die() { echo "coverage.sh: $1" >&2; exit "${2:-1}"; }

JOBS=4
LIST=""
while [ $# -gt 0 ]; do
    case "$1" in
        --jobs) [ $# -ge 2 ] || die "--jobs needs a number" 2
                [[ "$2" =~ ^[1-9][0-9]*$ ]] || die "--jobs needs a positive number, got '$2'" 2
                JOBS="$2"; shift 2 ;;
        --list) [ $# -ge 2 ] && [ -n "$2" ] || die "--list needs a file name" 2
                LIST="$2"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) die "unknown argument '$1' (try --help)" 2 ;;
    esac
done

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
[ -f CMakePresets.json ] && [ -d src/kirito ] || die "run from a Kirito checkout (no CMakePresets.json or src/kirito in $ROOT)" 2
"$ROOT/tools/scripts/check_env.sh" --quiet || die "the toolchain does not match tools/versions.env (see above)" 2

# gcov must come from the same GCC as the compiler, or it cannot read the .gcno/.gcda files.
. "$ROOT/tools/versions.env"
GCOV="gcov-${GXX_MIN}"
command -v "$GCOV" >/dev/null || die "$GCOV not found: install the gcov that ships with g++-${GXX_MIN} (package gcc-${GXX_MIN})" 2
gxx_ver="$(g++ -dumpfullversion)"; gcov_ver="$("$GCOV" --version | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | head -1)"
[ "$gxx_ver" = "$gcov_ver" ] || die "g++ is $gxx_ver but $GCOV is $gcov_ver: they must be the same GCC" 2

# One heavy job at a time: a second compiler beside this build can exhaust the memory of the machine.
if pgrep -x cc1plus >/dev/null 2>&1 || pgrep -x ninja >/dev/null 2>&1; then
    die "another build is running (cc1plus/ninja); wait for it to finish" 2
fi

BUILD="$ROOT/build-cov"
[ -n "$LIST" ] || LIST="$BUILD/never-executed.txt"

echo "[coverage] configuring and building ki with --coverage into $BUILD"
cmake --preset coverage >/dev/null || die "cmake --preset coverage failed"
cmake --build "$BUILD" --target ki -j 1 || die "the coverage build of ki failed"
# Counters from an earlier run would add to this one.
find "$BUILD" -name '*.gcda' -delete

echo "[coverage] running the golden scripts and error cases ($JOBS at a time)"
if ! ctest --test-dir "$BUILD" -R '^(script_|error_)' -j "$JOBS" --timeout 600 --output-on-failure > "$BUILD/ctest.log" 2>&1; then
    tail -20 "$BUILD/ctest.log" >&2
    die "tests failed under the coverage build (full log: $BUILD/ctest.log); coverage of a failing suite is not reported"
fi
grep -E 'tests passed' "$BUILD/ctest.log" || true

GCDA="$(find "$BUILD" -name 'main.cpp.gcda' -print -quit)"
[ -n "$GCDA" ] || die "no main.cpp.gcda under $BUILD: the instrumented ki never ran"

echo "[coverage] collecting line counts with $GCOV"
GCOVDIR="$BUILD/gcov"
rm -rf "$GCOVDIR"; mkdir -p "$GCOVDIR"
# Naming the object file (not its directory) makes gcov read main.cpp.gcda, the name CMake gives the counters.
( cd "$GCOVDIR" && "$GCOV" --preserve-paths --object-directory "${GCDA%.gcda}.o" "$ROOT/main.cpp" >/dev/null 2>gcov.err ) ||
    die "$GCOV failed: $(head -3 "$GCOVDIR/gcov.err")"
if grep -q 'cannot open' "$GCOVDIR/gcov.err"; then die "$GCOV found no counters: $(head -3 "$GCOVDIR/gcov.err")"; fi

python3 - "$GCOVDIR" "$ROOT" "$LIST" <<'PY'
import os, sys
gcov_dir, root, out = sys.argv[1:]
wanted = lambda src: src == os.path.join(root, "main.cpp") or (
    src.startswith(os.path.join(root, "src", "kirito") + os.sep) and src.endswith(".hpp"))
rows, summary = [], []
for name in sorted(os.listdir(gcov_dir)):
    if not name.endswith(".gcov"):
        continue
    with open(os.path.join(gcov_dir, name), encoding="utf-8", errors="replace") as fh:
        lines = fh.read().split("\n")
    src = next((l.split(":", 3)[3] for l in lines if l.split(":", 3)[1:3] == ["    0", "Source"]), None)
    if src is None or not wanted(os.path.realpath(src)):
        continue
    rel = os.path.relpath(os.path.realpath(src), root)
    executable = never = 0
    for l in lines:
        parts = l.split(":", 2)
        if len(parts) < 3 or not parts[1].strip().isdigit() or parts[1].strip() == "0":
            continue
        count = parts[0].strip()
        if count == "-":
            continue
        executable += 1
        if count in ("#####", "====="):
            never += 1
            rows.append(f"{rel}:{parts[1].strip()}: {parts[2].strip()}")
    summary.append((never, executable, rel))
with open(out, "w", encoding="utf-8") as fh:
    fh.write("\n".join(rows) + ("\n" if rows else ""))
total_never = sum(s[0] for s in summary)
total = sum(s[1] for s in summary)
if total == 0:
    sys.exit("coverage.sh: gcov reported no executable lines for src/kirito or main.cpp")
for never, executable, rel in sorted(summary, reverse=True):
    if never:
        print(f"{never:6d} of {executable:6d} lines never executed  {rel}")
print(f"[coverage] {total - total_never} of {total} lines executed ({100.0 * (total - total_never) / total:.1f}%); "
      f"{total_never} never executed, listed in {out}")
PY
