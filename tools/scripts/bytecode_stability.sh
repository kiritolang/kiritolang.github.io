#!/usr/bin/env bash
# Bytecode / semantic stability gate. Runs every golden `.ki` in tests/scripts/ through a
# chosen `ki` binary, checks that it exits with 0, and diffs stdout against the recorded
# `.expected`. Any drift is a stability breach — either the compiler changed something (intentional,
# requires updating fixtures) or the VM changed behaviour (unintentional, is the bug).
#
# The full CTest suite does the same thing plus much more, but this script is the "quick pre-commit
# check" — no configure, no build, no CTest setup: point it at a binary and go.
#
# Usage:
#   tools/scripts/bytecode_stability.sh                     # uses `ki` on PATH
#   tools/scripts/bytecode_stability.sh --ki dist/ki-linux-x64
#
# KI_TIMEOUT=SECONDS caps each program (default 300); a program that exceeds it counts as diverged.
#
# Exit status: 0 iff every fixture round-trips byte for byte (only \r is ignored) and exits with 0, 1 if any
# did not or none was found, 2 on bad usage.

set -u
cd "$(dirname "$0")/../.."

KI="ki"
while [ $# -gt 0 ]; do
    case "$1" in
        --ki) [ $# -ge 2 ] || { echo "--ki needs a path" >&2; exit 2; }; KI="$2"; shift 2 ;;
        -h|--help) sed -n '2,18p' "$0"; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done
command -v "$KI" >/dev/null 2>&1 || { echo "ki not found: $KI" >&2; exit 2; }
KI="$(command -v "$KI")"
KI_TIMEOUT="${KI_TIMEOUT:-300}"
[[ "$KI_TIMEOUT" =~ ^[1-9][0-9]*$ ]] || { echo "KI_TIMEOUT must be a positive integer, got '$KI_TIMEOUT'" >&2; exit 2; }
command -v timeout >/dev/null 2>&1 || { echo "'timeout' (coreutils) is required" >&2; exit 2; }

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

drift=0
total=0
for ki_file in tests/scripts/*.ki; do
    exp="${ki_file%.ki}.expected"
    [ -f "$exp" ] || continue
    total=$((total + 1))
    name="$(basename "${ki_file%.ki}")"
    args_file="${ki_file%.ki}.args"
    in_file="${ki_file%.ki}.in"
    args=()
    if [ -f "$args_file" ]; then
        while IFS= read -r tok || [ -n "$tok" ]; do args+=("$tok"); done < "$args_file"
    fi
    [ -f "$in_file" ] || in_file=/dev/null
    # A file, not $(...): command substitution drops trailing newlines, so a lost or extra final line passed.
    timeout "$KI_TIMEOUT" "$KI" "$ki_file" "${args[@]}" < "$in_file" 2>/dev/null | tr -d '\r' > "$tmp/out"
    rc=${PIPESTATUS[0]}
    if [ "$rc" -ne 0 ] || ! tr -d '\r' < "$exp" | cmp -s - "$tmp/out"; then
        actual="$(cat "$tmp/out")"; expected="$(tr -d '\r' < "$exp")"
        drift=$((drift + 1))
        printf "  DRIFT  %s (exit %d)\n" "$name" "$rc"
        diff <(printf '%s' "$expected") <(printf '%s' "$actual") | head -6 | sed 's/^/         /'
    fi
done
echo
echo "$total fixtures, $drift diverged"
[ "$total" -gt 0 ] || { echo "no fixtures found under tests/scripts" >&2; exit 1; }
[ "$drift" -eq 0 ]
