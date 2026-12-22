#!/usr/bin/env bash
# Run every deep-learning project and check each finishes with its "OK" line.
# Usage:  ./run_all.sh [path-to-ki]   (default: ../../build-release/ki; it needs TLS for the downloads)
set -u
[ $# -le 1 ] || { echo "usage: run_all.sh [path-to-ki]" >&2; exit 2; }
# A path given relative to where the script was started from must still name the binary after the cd below.
KI=""
if [ $# -ge 1 ]; then KI="$(realpath -- "$1" 2>/dev/null || printf '%s' "$1")"; fi
cd "$(dirname "$0")"
KI="${KI:-../../build-release/ki}"
if [ ! -x "$KI" ]; then
    echo "ki not found at '$KI' — build it (cmake --preset release && cmake --build build-release --target ki) or pass the path of a ki with TLS"
    exit 1
fi

fail=0
for f in [0-9][0-9]_*.ki; do
    printf '%-34s ' "$f"
    out="$("$KI" --lib lib "$f" 2>&1)"
    if printf '%s\n' "$out" | grep -q '^OK '; then
        echo "PASS  ($(printf '%s\n' "$out" | tail -1))"
    else
        echo "FAIL"
        printf '%s\n' "$out" | tail -3 | sed 's/^/    /'
        fail=1
    fi
done
[ "$fail" -eq 0 ] && echo "ALL PROJECTS OK" || echo "SOME PROJECTS FAILED"
exit "$fail"
