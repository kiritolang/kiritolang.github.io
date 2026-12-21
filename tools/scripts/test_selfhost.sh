#!/usr/bin/env bash
# test_selfhost.sh — run the golden and error suites through the self-hosted interpreter (Kirito written in
# Kirito), several programs at a time. Which programs are in scope is decided by
# examples/big_projects/selfhost/harness.ki.
#
# Usage:  tools/scripts/test_selfhost.sh --ki PATH [--jobs N] [--timeout SEC] [--full] [--ki-flag FLAG]... [NAME...]
#   --ki PATH      interpreter to run on; must be built from this tree's version
#   --jobs N       programs at once (default: half the cores)
#   --timeout SEC  limit per program (default 600); a timeout counts as a failure
#   --full         include the slow programs
#   --ki-flag F    extra interpreter flag, e.g. --ki-flag --no-inline (repeatable)
#   NAME...        only these programs, in scope or not: scripts/NAME (or just NAME) and errors/NAME
# Exit: 0 all passed · 1 failures · 2 bad usage
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."

usage() { echo "test_selfhost.sh: $* (try --help)" >&2; exit 2; }
number() { case "${2:-}" in ''|*[!0-9]*|0*) usage "$1 needs a positive number" ;; esac; }
KI="" JOBS="$(( ($(nproc) + 1) / 2 ))" LIMIT=600 FULL="" FLAGS=() NAMES=()
while [ $# -gt 0 ]; do
    case "$1" in
        --ki)      KI="${2:-}"; shift 2 || usage "--ki needs a path" ;;
        --jobs)    number --jobs "${2:-}"; JOBS="$2"; shift 2 ;;
        --timeout) number --timeout "${2:-}"; LIMIT="$2"; shift 2 ;;
        --full)    FULL=full; shift ;;
        --ki-flag) [ -n "${2:-}" ] || usage "--ki-flag needs a flag"; FLAGS+=("$2"); shift 2 ;;
        -h|--help) sed -n '2,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        -*)        usage "unknown option '$1'" ;;
        *)         NAMES+=("$1"); shift ;;
    esac
done
[ -x "$KI" ] || usage "--ki must name an executable interpreter (got '$KI')"
KI="$(realpath "$KI")"
# A stale binary gives results about some other version of the language.
want="$(sed -n 's/.*kVersion = "\(.*\)".*/\1/p' src/kirito/version.hpp)"
case "$("$KI" --version)" in *" $want") ;; *) usage "$KI is '$("$KI" --version)', but this tree is $want" ;; esac

HERE=examples/big_projects/selfhost
if [ "${#NAMES[@]}" -eq 0 ]; then
    mapfile -t NAMES < <("$KI" --lib "$HERE/lib" "$HERE/run_tests.ki" --list $FULL)
fi
[ "${#NAMES[@]}" -gt 0 ] || { echo "test_selfhost.sh: no programs selected" >&2; exit 1; }

RESULTS="$(mktemp -d)"; trap 'rm -rf "$RESULTS"' EXIT
export KI HERE LIMIT RESULTS FLAGS_LINE="${FLAGS[*]:-}"
run_one() {
    local start=$SECONDS out rc=0 result="$RESULTS/${1//\//_}"
    # Its own folder for temporary files: the same program may be running elsewhere, in the native suite say.
    local scratch="$RESULTS/tmp/${1//\//_}"; mkdir -p "$scratch"
    # shellcheck disable=SC2086  # flags are single words by construction
    out="$(TMPDIR="$scratch" timeout "$LIMIT" "$KI" $FLAGS_LINE --lib "$HERE/lib" "$HERE/run_one.ki" "$1" 2>&1)" || rc=$?
    case "$rc" in
        # run_one.ki ends with "PASS NAME": exit 0 alone is also what a host that ran nothing would give.
        0)   if [ "$(tail -n 1 <<< "$out")" = "PASS $1" ]; then echo "$((SECONDS - start)) $1" > "$result.pass"
             else echo "FAIL $1  (exit 0 without a PASS line)" > "$result.fail"; fi ;;
        124) echo "FAIL $1  (no result within ${LIMIT}s)" > "$result.fail" ;;
        *)   out="$(tail -n 1 <<< "$out")"; [[ "$out" == "FAIL $1"* ]] || out="FAIL $1  (exit $rc: $out)"
             echo "$out" > "$result.fail" ;;
    esac
}
export -f run_one
echo "self-host: ${#NAMES[@]} programs, $JOBS at a time"
printf '%s\0' "${NAMES[@]}" | xargs -0 -P "$JOBS" -I{} bash -c 'run_one "$1"' _ {}

passed="$(find "$RESULTS" -name '*.pass' | wc -l)"
find "$RESULTS" -name '*.fail' -exec cat {} + | sort
echo "slowest: $(find "$RESULTS" -name '*.pass' -exec cat {} + | sort -rn | head -5 | awk '{printf "%s %ss  ", $2, $1}')"
echo "self-host: $passed passed, $(( ${#NAMES[@]} - passed )) failed, of ${#NAMES[@]}"
[ "$passed" -eq "${#NAMES[@]}" ]
