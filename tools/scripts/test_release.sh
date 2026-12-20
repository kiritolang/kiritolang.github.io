#!/usr/bin/env bash
# Run the end-to-end .ki test suites against the RELEASE executables in dist/ — i.e. exercise the
# actual `ki` interpreter binary, not the in-tree C++ unit tests. Two suites are run per binary:
#
#   tests/scripts/*.ki  -> stdout must exactly match the matching .expected (a .in file, if present,
#                          is fed on stdin).
#   tests/errors/*.ki   -> the program must exit non-zero and its stderr must contain every line of
#                          the matching .experr (each line is a required substring).
#
# Linux binaries run natively; Windows .exe binaries run under Wine (sudo apt-get install -y wine64), the
# 32-bit one with the DLL set from tools/scripts/setup_x86.sh.
#
# Usage:
#   scripts/test_release.sh                 # test every binary found in dist/
#   scripts/test_release.sh ./build/ki      # test one specific interpreter
#   scripts/test_release.sh path/ki.exe wine64   # test one binary through a runner (e.g. wine)
# JOBS=N sets how many programs run at a time (default: a third of the cores).

set -u
cd "$(dirname "$0")/../.."

# One program against one interpreter: check_golden|check_error <case.ki> <runner argv...>; prints a line on
# failure. Carriage returns are stripped from both sides before comparing: a Windows binary's stdout/stderr is
# CRLF (the CRT translates \n), while the golden fixtures are LF, so the comparison is of logical output.
check_golden() {
    local s="$1" in args=() argf tok actual rc; shift
    in="${s%.ki}.in"; [ -f "$in" ] || in=/dev/null
    # Optional `<name>.args` sidecar (one argv token per line) supplies the script's command-line
    # arguments, so an arglist/argmain test runs with identical argv in every runner.
    argf="${s%.ki}.args"
    if [ -f "$argf" ]; then while IFS= read -r tok || [ -n "$tok" ]; do args+=("$tok"); done < "$argf"; fi
    # The exit code counts too: a sanitizer that aborts at shutdown has already printed the right output.
    actual="$("$@" "$s" "${args[@]}" < "$in" 2>/dev/null)"; rc=$?
    [ "$rc" -eq 0 ] && [ "${actual//$'\r'/}" = "$(tr -d '\r' < "${s%.ki}.expected")" ] || echo "  FAIL       $s (exit $rc)"
}
check_error() {
    local s="$1" err rc n; shift
    err="$("$@" "$s" < /dev/null 2>&1 >/dev/null)"; rc=$?
    err="${err//$'\r'/}"
    [ "$rc" -ne 0 ] || { echo "  FAIL(err)  $s (exit 0)"; return; }
    while IFS= read -r n || [ -n "$n" ]; do
        n="${n%$'\r'}"
        case "$err" in *"$n"*) ;; *) echo "  FAIL(err)  $s (no '$n')"; return ;; esac
    done < "${s%.ki}.experr"
}
export -f check_golden check_error

# run_suite <label> <runner argv...>   (the .ki path is appended to the runner); JOBS programs at a time
JOBS="${JOBS:-$(( ($(nproc) + 2) / 3 ))}"
run_suite() {
    local label="$1" s failures failed goldens=() errors=(); shift
    for s in tests/scripts/*.ki; do
        case "$label:$s" in *.exe:*/unit_sys_binary.ki) continue ;; esac   # drives cat, wc and od
        [ ! -f "${s%.ki}.expected" ] || goldens+=("$s")
    done
    for s in tests/errors/*.ki; do [ ! -f "${s%.ki}.experr" ] || errors+=("$s"); done
    [ "${#goldens[@]}" -gt 0 ] && [ "${#errors[@]}" -gt 0 ] || { echo "test_release.sh: no test programs found" >&2; return 1; }
    failures="$(printf '%s\0' "${goldens[@]}" | xargs -0 -P "$JOBS" -I{} bash -c 'check_golden "$@"' _ {} "$@"
                printf '%s\0' "${errors[@]}" | xargs -0 -P "$JOBS" -I{} bash -c 'check_error "$@"' _ {} "$@")"
    failed="$(grep -c . <<< "$failures")"
    [ "$failed" -eq 0 ] || sort <<< "$failures"
    echo "[$label] $(( ${#goldens[@]} + ${#errors[@]} - failed )) passed, $failed failed"
    [ "$failed" -eq 0 ]
}

# Pick a Wine runner for .exe binaries, if available.
wine_runner() {
    case "$1" in
        *x86.exe) [ -x .deps/x86/bin/wine-x86 ] && echo "$PWD/.deps/x86/bin/wine-x86" ;;
        *)        command -v wine64 || command -v wine ;;
    esac || true
}

rc=0

# explicit binary given on the command line
if [ "$#" -ge 1 ]; then
    bin="$1"; shift
    run_suite "$(basename "$bin")" "$@" "$bin" || rc=1
    exit "$rc"
fi

# otherwise: every binary in dist/
shopt -s nullglob
found=0
for bin in dist/ki-linux-* ; do
    found=1; echo "=== $(basename "$bin") ==="
    run_suite "$(basename "$bin")" "$bin" || rc=1
done
for bin in dist/ki-windows-*.exe ; do
    found=1; echo "=== $(basename "$bin") ==="
    w="$(wine_runner "$bin")"
    if [ -n "$w" ]; then run_suite "$(basename "$bin")" "$w" "$bin" || rc=1
    else echo "  FAIL: no runner — sudo apt-get install -y wine64, and tools/scripts/setup_x86.sh for x86"; rc=1; fi
done
# Sanitizer builds from build_all.sh — run the same suites with the sanitizer runtime active so a
# third party gets a vetted, working interpreter. A sanitizer finding aborts the run loudly; leak
# detection is left off here (the interpreter's exit-time roots are noisy and off-topic for a smoke
# test — a third party can re-enable it via ASAN_OPTIONS).
for bin in dist/debug-asan dist/debug-tsan ; do
    [ -e "$bin" ] || continue
    found=1; echo "=== $(basename "$bin") ==="
    case "$bin" in
        *asan) ASAN_OPTIONS="halt_on_error=1:abort_on_error=1:detect_leaks=0" \
               UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
               run_suite "$(basename "$bin")" "$bin" || rc=1 ;;
        # ThreadSanitizer maps a fixed shadow region at startup and aborts with "unexpected memory
        # mapping" when the kernel's ASLR entropy places the binary where it expects shadow to go — so
        # run it with ASLR disabled (setarch -R), exactly as post_work_check.sh does. Without this the
        # process exits before running a single test and EVERY case reports as failed.
        *tsan) runner=("$bin")
               command -v setarch >/dev/null 2>&1 && runner=(setarch "$(uname -m)" -R "$bin")
               TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1" \
               run_suite "$(basename "$bin")" "${runner[@]}" || rc=1 ;;
    esac
done
[ "$found" -eq 0 ] && { echo "no dist/ki-* binaries found — run scripts/build_all.sh first"; exit 1; }
exit "$rc"
