#!/usr/bin/env bash
# Run every big_projects/ project's own test suite against a `ki` interpreter. Each project supplies
# its own test entry point in one of three conventions:
#
#   1. Golden text output — `<proj>/test_<proj>.ki` prints an output that must byte-match
#      `<proj>/test_<proj>.expected`. (cronki, feedreader, kirdown, ledger, snip)
#   2. Self-asserting Kirito test — `<proj>/test_*.ki` runs `assert`s and prints a
#      "N passed, 0 failed" / "ALL TESTS PASSED" line. Exit 0 iff every assertion held.
#      (kgrad: test_kgrad.ki + test_extra.ki;
#       selfhost: a Kirito interpreter written in Kirito, run over the golden and error
#       suites; slow, so it's opt-in via --selfhost.)
#   3. Python harness — a `test_client.py` (functional + adversarial) and, where present, a
#      `test_concurrent.py`. Both accept `--ki PATH` and launch the server themselves.
#      (sqldb, sqldb_kwargs, webserver, webserver_kwargs)
#
# Usage:
#   tools/scripts/test_big_projects.sh                          # uses `ki` on PATH
#   tools/scripts/test_big_projects.sh --ki dist/ki-linux-x64   # or a specific binary
#   tools/scripts/test_big_projects.sh --selfhost               # also run the slow self-host pass
#
# The self-host suite is skipped by default only because it takes minutes: it interprets Kirito in Kirito over
# a thousand programs. Pass --selfhost to include it; it must pass.
#
# KI_TIMEOUT=SECONDS caps each Kirito test program (default 300); one that exceeds it fails (exit 124). The
# self-host pass has its own per-program limit, and the Python harnesses bound their own server calls.
#
# Exit status: 0 iff every suite passed, 1 if any failed, 2 on bad usage.

set -u
cd "$(dirname "$0")/../.."

KI="ki"
SELFHOST=0
while [ $# -gt 0 ]; do
    case "$1" in
        --ki)       [ $# -ge 2 ] || { echo "--ki needs a path" >&2; exit 2; }; KI="$2"; shift 2 ;;
        --selfhost) SELFHOST=1; shift ;;
        -h|--help) sed -n '2,27p' "$0"; exit 0 ;;
        *) echo "unknown option: $1" >&2; exit 2 ;;
    esac
done
command -v "$KI" >/dev/null 2>&1 || { echo "ki not found: $KI" >&2; exit 2; }
command -v realpath >/dev/null 2>&1 || { echo "'realpath' (coreutils) is required" >&2; exit 2; }
# absolute path so the python harnesses (which cd into their own dir) find it: `command -v` keeps a relative
# path such as ./ki-release relative.
KI="$(realpath "$(command -v "$KI")")"
command -v python3 >/dev/null 2>&1 || { echo "python3 required for sqldb / webserver harnesses" >&2; exit 2; }
KI_TIMEOUT="${KI_TIMEOUT:-300}"
[[ "$KI_TIMEOUT" =~ ^[1-9][0-9]*$ ]] || { echo "KI_TIMEOUT must be a positive integer, got '$KI_TIMEOUT'" >&2; exit 2; }
command -v timeout >/dev/null 2>&1 || { echo "'timeout' (coreutils) is required" >&2; exit 2; }

pass=0; fail=0; skip=0
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

run() {
    local name="$1"; shift
    if "$@" >"$tmp/out" 2>"$tmp/err"; then
        printf "  PASS  %s\n" "$name"
        pass=$((pass + 1))
    else
        local rc=$?
        printf "  FAIL  %s (exit %d)\n" "$name" "$rc"
        tail -8 "$tmp/err" 2>/dev/null | sed 's/^/          /'
        fail=$((fail + 1))
    fi
}

# Byte-compare stdout to a matching .expected. CRLF is normalized so a Windows-built ki (running
# under wine) matches the LF fixture.
run_golden() {
    local ki_file="$1"; shift
    local name; name="$(realpath --relative-to="$PWD" "$ki_file")"
    local exp="${ki_file%.ki}.expected"
    if [ ! -f "$exp" ]; then
        printf "  FAIL  %s (no .expected)\n" "$name"; fail=$((fail + 1)); return
    fi
    local rc=0
    timeout "$KI_TIMEOUT" "$KI" "$@" "$ki_file" >"$tmp/out" 2>"$tmp/err" || rc=$?
    if [ "$rc" -ne 0 ]; then
        printf "  FAIL  %s (exit %d)\n" "$name" "$rc"
        tail -8 "$tmp/err" 2>/dev/null | sed 's/^/          /'
        fail=$((fail + 1)); return
    fi
    if diff -q <(tr -d '\r' < "$tmp/out") <(tr -d '\r' < "$exp") >/dev/null; then
        printf "  PASS  %s\n" "$name"
        pass=$((pass + 1))
    else
        printf "  FAIL  %s (stdout != .expected)\n" "$name"
        diff <(tr -d '\r' < "$exp") <(tr -d '\r' < "$tmp/out") | head -12 | sed 's/^/          /'
        fail=$((fail + 1))
    fi
}

GOLDEN_PROJECTS=(cronki feedreader kirdown ledger snip)
SERVER_PROJECTS=(sqldb sqldb_kwargs webserver webserver_kwargs)
# A project in none of the groups below would go untested without anyone noticing.
for d in examples/big_projects/*/; do
    proj="$(basename "$d")"
    case " ${GOLDEN_PROJECTS[*]} ${SERVER_PROJECTS[*]} kgrad selfhost " in
        *" $proj "*) ;;
        *) printf "  FAIL  %s (not run by %s: add it there)\n" "${d%/}" "$0"; fail=$((fail + 1)) ;;
    esac
done

# --- golden-output projects -----------------------------------------------------------------
for proj in "${GOLDEN_PROJECTS[@]}"; do
    d="examples/big_projects/$proj"
    run_golden "$d/test_$proj.ki"
done

# --- library .ki unit tests (a project whose runtime entry point is a server/Python harness still
#     gets fast, deterministic .ki coverage of its pure library layer) ------------------------------
for proj in "${SERVER_PROJECTS[@]}"; do
    d="examples/big_projects/$proj"
    [ -f "$d/test_$proj.ki" ] || continue
    if [ -d "$d/lib" ]; then run_golden "$d/test_$proj.ki" --lib "$d/lib"   # ki refuses a --lib that does not exist
    else run_golden "$d/test_$proj.ki"; fi
done

# --- self-asserting Kirito tests ------------------------------------------------------------
run examples/big_projects/kgrad/test_kgrad.ki \
    timeout "$KI_TIMEOUT" "$KI" --lib examples/big_projects/kgrad/lib \
    examples/big_projects/kgrad/test_kgrad.ki
run examples/big_projects/kgrad/test_extra.ki \
    timeout "$KI_TIMEOUT" "$KI" --lib examples/big_projects/kgrad/lib \
    examples/big_projects/kgrad/test_extra.ki

if [ "$SELFHOST" -eq 1 ]; then
    run examples/big_projects/selfhost tools/scripts/test_selfhost.sh --ki "$KI"
else
    printf "  SKIP  examples/big_projects/selfhost/run_tests.ki (opt-in via --selfhost)\n"
    skip=$((skip + 1))
fi

# --- Python harnesses (sqldb, webserver, their _kwargs twins, and the HTTP client) ---------------------------
for proj in "${SERVER_PROJECTS[@]}"; do
    d="examples/big_projects/$proj"
    for harness in test_client.py test_concurrent.py; do
        if [ -f "$d/$harness" ]; then
            run "$d/$harness" \
                bash -c "cd '$d' && python3 '$harness' --ki '$KI'"
        fi
    done
done
run examples/http_client/test_client.py python3 examples/http_client/test_client.py --ki "$KI"

echo
echo "$pass passed, $fail failed, $skip skipped"
[ "$fail" -eq 0 ]
