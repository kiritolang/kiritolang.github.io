#!/usr/bin/env bash
# Run every runnable program in examples/ against a `ki` interpreter. Each example must exit 0, and its stdout
# must equal examples/<name>.expected byte for byte. An example whose output is not fixed (it prints timings) runs
# through run_unchecked, which names the reason; an example with neither is a failure. Network-only demos are
# skipped.
#
# Usage:
#   tools/scripts/test_examples.sh                 # uses `ki` from PATH
#   tools/scripts/test_examples.sh --ki PATH       # or a specific binary (e.g. dist/ki-linux-x64)
#
# KI_TIMEOUT=SECONDS caps each example (default 300); one that exceeds it fails (exit 124).
#
# Exit status: 0 iff every example passed, 1 if any failed, 2 on bad usage.

set -u
cd "$(dirname "$0")/../.."

KI="ki"
while [ $# -gt 0 ]; do
    case "$1" in
        --ki) [ $# -ge 2 ] || { echo "--ki needs a path" >&2; exit 2; }; KI="$2"; shift 2 ;;
        -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done

command -v "$KI" >/dev/null 2>&1 || { echo "ki not found: $KI" >&2; exit 2; }
KI_TIMEOUT="${KI_TIMEOUT:-300}"
[[ "$KI_TIMEOUT" =~ ^[1-9][0-9]*$ ]] || { echo "KI_TIMEOUT must be a positive integer, got '$KI_TIMEOUT'" >&2; exit 2; }
command -v timeout >/dev/null 2>&1 || { echo "'timeout' (coreutils) is required" >&2; exit 2; }

pass=0; fail=0; skip=0
declare -A seen=()   # every example run or skipped, so one nobody added below is a failure, not silently untested
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

# run_unchecked <example.ki> <reason> <argv...>: exit status only, for an example whose output varies.
run_unchecked() {
    local name="$1" reason="$2"; shift 2
    seen["$name"]=1
    if timeout "$KI_TIMEOUT" "$@" >"$tmp/out" 2>"$tmp/err"; then
        printf "  PASS  %s (exit status only: %s)\n" "$name" "$reason"
        pass=$((pass + 1))
    else
        local rc=$?
        printf "  FAIL  %s (exit %d)\n" "$name" "$rc"
        tail -6 "$tmp/err" 2>/dev/null | sed 's/^/          /'
        fail=$((fail + 1))
    fi
}

# run <example.ki> <argv...>: exit 0 and stdout equal to <example>.expected.
run() {
    local name="$1" expected="${1%.ki}.expected" rc=0; shift
    seen["$name"]=1
    if [ ! -f "$expected" ]; then
        printf "  FAIL  %s (no %s: add it, or run the example with run_unchecked and a reason)\n" "$name" "$expected"
        fail=$((fail + 1)); return
    fi
    timeout "$KI_TIMEOUT" "$@" >"$tmp/out" 2>"$tmp/err" || rc=$?
    if [ "$rc" -ne 0 ]; then
        printf "  FAIL  %s (exit %d)\n" "$name" "$rc"
        tail -6 "$tmp/err" 2>/dev/null | sed 's/^/          /'
        fail=$((fail + 1))
    elif ! cmp -s "$expected" "$tmp/out"; then
        printf "  FAIL  %s (output differs from %s)\n" "$name" "$expected"
        diff "$expected" "$tmp/out" | head -8 | sed 's/^/          /'
        fail=$((fail + 1))
    else
        printf "  PASS  %s\n" "$name"
        pass=$((pass + 1))
    fi
}

skip_note() {
    seen["$1"]=1
    printf "  SKIP  %s (%s)\n" "$1" "$2"
    skip=$((skip + 1))
}

# --- standalone examples ---------------------------------------------------------------------
run examples/complex_linsolve.ki    "$KI" --lib examples/lib examples/complex_linsolve.ki
run_unchecked examples/domain_suffix_bench.ki "it prints timings" "$KI" examples/domain_suffix_bench.ki
run examples/rpn_calculator.ki      "$KI" examples/rpn_calculator.ki
run examples/stats.ki               "$KI" examples/stats.ki
run examples/tabular_iris.ki        "$KI" examples/tabular_iris.ki
run examples/tabular_sales.ki       "$KI" examples/tabular_sales.ki
run examples/tabular_survey.ki      "$KI" examples/tabular_survey.ki
run examples/todo.ki                "$KI" examples/todo.ki
run examples/trie.ki                "$KI" examples/trie.ki
run examples/wordcount.ki           "$KI" examples/wordcount.ki

# --- two-step pair: gen_systems writes /tmp/system_*.txt, solve_systems reads them ----------
run examples/gen_systems.ki         "$KI" examples/gen_systems.ki
run examples/solve_systems.ki       "$KI" --lib examples/lib examples/solve_systems.ki

# --- deliberately skipped ------------------------------------------------------------------
skip_note examples/rule34_download.ki "network I/O (calls rule34.xxx API)"

for f in examples/*.ki; do
    [ -n "${seen[$f]:-}" ] || { printf "  FAIL  %s (not run by %s: add it there)\n" "$f" "$0"; fail=$((fail + 1)); }
done

echo
echo "$pass passed, $fail failed, $skip skipped"
[ "$fail" -eq 0 ]
