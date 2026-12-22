#!/usr/bin/env bash
# prepare_release.sh — assemble everything to publish into a single release/ directory:
#
#   release/ki-linux-x64        the shippable Linux interpreter (Release, static-as-possible, TLS on)
#   release/ki-windows-x64.exe  the shippable Windows interpreter (fully static mingw-w64 cross-build)
#   release/ki-linux-x86        both again for 32-bit x86
#   release/ki-windows-x86.exe
#   release/debug_builds.zip    the asan + tsan sanitizer interpreters (maximal compression)
#   release/docs.zip            the entire docs/ directory (maximal compression)
#
# The binaries are produced by tools/scripts/build_all.sh (into dist/); this script drives that
# build, then copies the shippable interpreters and packs the sanitizer builds + docs into zips.
# Finally it SMOKE-TESTS every release executable with the end-to-end .ki suites (via
# tools/scripts/test_release.sh) — this is NON-BLOCKING: a failing test never aborts the assembly, it is
# just reported so you can decide whether to ship, with a recap of which executable failed which tests.
# Prerequisites are build_all.sh's — for the Windows binary you need mingw-w64:
#   sudo apt-get install -y build-essential cmake ninja-build git perl libssl-dev mingw-w64
#
# Usage:  tools/scripts/prepare_release.sh [--no-build] [--no-test] [--out=DIR]
#   --no-build   reuse the existing dist/ (skip the multi-minute rebuild) — for iterating on packaging
#   --no-test    skip the post-assembly release smoke-test
#   --out=DIR    release directory to assemble (default: release)

set -euo pipefail
cd "$(dirname "$0")/../.."

BINARIES=(ki-linux-x64 ki-windows-x64.exe ki-linux-x86 ki-windows-x86.exe)
OUT="release"
SKIP_BUILD=0
SKIP_TEST=0
for a in "$@"; do
    case "$a" in
        --no-build) SKIP_BUILD=1 ;;
        --no-test)  SKIP_TEST=1 ;;
        --out=*)    OUT="${a#--out=}" ;;
        -h|--help)  grep -E '^# ' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "unknown argument: $a (see --help)" >&2; exit 2 ;;
    esac
done

require() { [ -f "$1" ] || { echo "ERROR: expected $1 but it is missing." >&2; exit 1; }; }
# The packing tools, checked before the multi-minute build rather than after it.
for tool in zip sha256sum python3; do
    command -v "$tool" >/dev/null 2>&1 || { echo "ERROR: '$tool' is required to assemble a release; install it first." >&2; exit 1; }
done

# 1. Build every binary into dist/ (Linux + Windows Release for x64 and x86, asan + tsan sanitizer builds).
if [ "$SKIP_BUILD" -eq 1 ]; then
    echo "prepare-release: --no-build — reusing existing dist/"
else
    tools/scripts/build_all.sh
fi

# 2. A fresh, clean release directory. Normalize $OUT to an ABSOLUTE path so a `cd`-into-subdir step
#    (the zip below) can reference it regardless of the current directory — and so `--out=/abs/path`
#    works, not just a relative name.
#    The directory is emptied first, so it must be one this script made (it holds SHA256SUMS) or not exist yet:
#    `--out=docs` must never delete the documentation.
[ -n "$OUT" ] || { echo "ERROR: --out needs a directory name" >&2; exit 2; }
if [ -e "$OUT" ] && [ -n "$(ls -A "$OUT" 2>/dev/null)" ] && [ ! -f "$OUT/SHA256SUMS" ]; then
    echo "ERROR: $OUT exists and is not a release directory (no SHA256SUMS); name a new or earlier release directory" >&2
    exit 2
fi
rm -rf "$OUT"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"

# 3. The shippable interpreters, copied as-is.
for bin in "${BINARIES[@]}"; do
    require "dist/$bin"
    cp "dist/$bin" "$OUT/$bin"
done

# 4. debug_builds.zip — the asan + tsan interpreters, flat, maximal compression (-9).
require dist/debug-asan
require dist/debug-tsan
rm -f "$OUT/debug_builds.zip"
( cd dist && zip -9 -j "$OUT/debug_builds.zip" debug-asan debug-tsan >/dev/null )
echo "packed  $OUT/debug_builds.zip"

# 5. docs.zip — the entire docs/ tree, rebuilt fresh so the shipped site is current, maximal compression.
python3 docs/build_docs.py >/dev/null
rm -f "$OUT/docs.zip"
zip -9 -r "$OUT/docs.zip" docs >/dev/null
echo "packed  $OUT/docs.zip"

# 6. SHA256SUMS — checksums of every published asset, in standard `sha256sum` format ("<hex>  <name>").
#    `kpm update-ki` downloads this file and verifies the interpreter binary against it before swapping
#    it in, so a corrupted or tampered download is never executed. Must be uploaded with the release.
rm -f "$OUT/SHA256SUMS"
( cd "$OUT" && sha256sum "${BINARIES[@]}" debug_builds.zip docs.zip > SHA256SUMS )
echo "wrote   $OUT/SHA256SUMS"

echo "=================================================================="
echo "release assembled in $OUT/:"
ls -la "$OUT"

# 6. Smoke-test the release executables with the end-to-end .ki suites — NON-BLOCKING. A failing test
#    never aborts the assembly (the release above is already complete); it is reported so you can decide
#    whether to ship. test_release.sh (no args) runs every dist/ binary: the Linux ones, the Windows ones
#    (under Wine, if installed), and the asan + tsan sanitizer builds. It already groups its output per
#    binary ("=== <exe> ===" header + "FAIL <script>" lines + a per-binary tally); we tee that and add a
#    concise which-executable-failed-which-tests recap at the end.
if [ "$SKIP_TEST" -eq 1 ]; then
    echo "=================================================================="
    echo "prepare-release: --no-test — skipping the release smoke-test."
    exit 0
fi
echo "=================================================================="
echo "release smoke-test (tools/scripts/test_release.sh — NON-BLOCKING; failures are reported, not fatal):"
# A large stack so the recursion-depth-guard .ki tests don't spuriously overflow the sanitizer builds
# (asan/tsan frames are much fatter — same headroom post_work_check.sh uses).
ulimit -s 262144 2>/dev/null || true
tlog="$(mktemp)"
set +e                                    # test failures must NOT trip `set -e` and abort the release
tools/scripts/test_release.sh 2>&1 | tee "$tlog"
test_rc=${PIPESTATUS[0]}
set -e
echo "------------------------------------------------------------------"
# Per-binary tallies look like:  [ki-linux-x64] 559 passed, 3 failed. The exit status decides, not the tallies: a
# binary that could not run at all (no Wine, an interpreter that does not start) prints no tally.
if [ "$test_rc" -ne 0 ]; then
    echo "RELEASE SMOKE-TEST: FAILURES (release still assembled in $OUT/ — review before shipping):"
    # exe -> the FAIL lines under its "=== exe ===" header, then the tally
    awk '
        /^=== .* ===$/ { exe = $0; gsub(/^=== | ===$/, "", exe); next }
        /^  FAIL/       { sub(/^ +/, "", $0); print "  " exe ": " $0 }
        /\] [0-9]+ passed, [1-9][0-9]* failed/ { print "  -> " $0 }
    ' "$tlog"
    echo "  (test_release.sh exited $test_rc)"
else
    echo "RELEASE SMOKE-TEST: all release executables passed every .ki suite."
fi
rm -f "$tlog"
