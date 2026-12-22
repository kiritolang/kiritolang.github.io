#!/usr/bin/env bash
# Run the end-to-end .ki test suites against the RELEASE executables in dist/ — i.e. exercise the
# actual `ki` interpreter binary, not the in-tree C++ unit tests. Two suites are run per binary:
#
#   tests/scripts/*.ki  -> stdout must exactly match the matching .expected (a .in file, if present,
#                          is fed on stdin).
#   tests/errors/*.ki   -> the program must exit 1 (a reported error, not a crash) and its stderr must contain every line of
#                          the matching .experr (each line is a required substring).
#
# Linux binaries run natively; Windows .exe binaries run under Wine (sudo apt-get install -y wine64), the
# 32-bit one with the DLL set from tools/scripts/setup_x86.sh.
#
# Goldens the CMake suite does not register for a build are skipped here too, read from the same lists in
# tests/CMakeLists.txt: tls_only_scripts when the binary reports crypto.enabled False (dist/debug-* are built without
# OpenSSL), python_tls_scripts for a Windows binary or without python3 and the openssl command, and no_sanitizer_scripts for the sanitizer builds dist/debug-asan and dist/debug-tsan, which run with the
# post-work gate's sanitizer options and stack. Each run names what it skipped and why.
#
# Usage:
#   tools/scripts/test_release.sh                 # test every binary found in dist/
#   tools/scripts/test_release.sh ./build/ki      # test one specific interpreter
#   tools/scripts/test_release.sh path/ki.exe wine64   # test one binary through a runner (e.g. wine)
# JOBS=N sets how many programs run at a time (default: a third of the cores); KI_TIMEOUT=SECONDS caps each
# program (default 300).

set -u
cd "$(dirname "$0")/../.."

# One program against one interpreter: check_golden|check_error <case.ki> <runner argv...>; prints a line on
# failure. Carriage returns are stripped from both sides before comparing: a Windows binary's stdout/stderr is
# CRLF (the CRT translates \n), while the golden fixtures are LF, so the comparison is of logical output.
check_golden() {
    local s="$1" in args=() argf tok out rc; shift
    in="${s%.ki}.in"; [ -f "$in" ] || in=/dev/null
    # Optional `<name>.args` sidecar (one argv token per line) supplies the script's command-line
    # arguments, so an arglist/argmain test runs with identical argv in every runner.
    argf="${s%.ki}.args"
    if [ -f "$argf" ]; then while IFS= read -r tok || [ -n "$tok" ]; do args+=("$tok"); done < "$argf"; fi
    # The exit code counts too: a sanitizer that aborts at shutdown has already printed the right output.
    # Compared as bytes through cmp: $(...) would drop trailing newlines from both sides.
    # Each program gets its own temporary directory, as the CMake runner gives it: goldens write fixed names there,
    # and several runs of this script (one per binary) may run at once.
    local tmp; tmp="$(mktemp -d)"
    out="$(mktemp)"
    TMPDIR="$tmp" TMP="$tmp" TEMP="$tmp" timeout "$KI_TIMEOUT" "$@" "$s" "${args[@]}" < "$in" 2>/dev/null \
        | tr -d '\r' > "$out"; rc=${PIPESTATUS[0]}
    { [ "$rc" -eq 0 ] && tr -d '\r' < "${s%.ki}.expected" | cmp -s - "$out"; } || echo "  FAIL       $s (exit $rc)"
    rm -rf "$out" "$tmp"
}
check_error() {
    local s="$1" err rc n tmp; shift
    tmp="$(mktemp -d)"
    err="$(TMPDIR="$tmp" TMP="$tmp" TEMP="$tmp" timeout "$KI_TIMEOUT" "$@" "$s" < /dev/null 2>&1 >/dev/null)"; rc=$?
    rm -rf "$tmp"
    err="${err//$'\r'/}"
    # A reported error exits 1; a crash or sanitizer abort after the right text is not a pass.
    [ "$rc" -eq 1 ] || { echo "  FAIL(err)  $s (exit $rc, expected 1)"; return; }
    local checked=0
    while IFS= read -r n || [ -n "$n" ]; do
        n="${n%$'\r'}"
        [ -n "$n" ] || continue
        checked=$((checked + 1))
        case "$err" in *"$n"*) ;; *) echo "  FAIL(err)  $s (no '$n')"; return ;; esac
    done < "${s%.ki}.experr"
    # As in run_ki_error.cmake: an .experr without text would let any failure pass.
    [ "$checked" -gt 0 ] || echo "  FAIL(err)  $s (${s%.ki}.experr lists no expected text)"
}
export -f check_golden check_error

# KI_TIMEOUT=SECONDS bounds each program (default 300), so a hang fails instead of blocking the run.
export KI_TIMEOUT="${KI_TIMEOUT:-300}"
[[ "$KI_TIMEOUT" =~ ^[1-9][0-9]*$ ]] || { echo "test_release.sh: KI_TIMEOUT must be a positive integer, got '$KI_TIMEOUT'" >&2; exit 2; }
command -v timeout >/dev/null 2>&1 || { echo "test_release.sh: 'timeout' (coreutils) is required" >&2; exit 2; }

# cmake_list NAME: the golden names of `set(NAME ...)` in tests/CMakeLists.txt, one per line. The lists live there
# alone; an empty result (a renamed or emptied list) is an error, never "nothing to skip".
cmake_list() {
    local names
    names="$(awk -v name="$1" '
        !inlist && $0 ~ "^[ \t]*set\\(" name "([ \t]|$)" { inlist = 1; sub("^[ \t]*set\\(" name, "") }
        inlist { closed = sub(/\).*/, ""); for (i = 1; i <= NF; i++) print $i; if (closed) exit }
    ' tests/CMakeLists.txt)"
    [ -n "$names" ] || { echo "test_release.sh: tests/CMakeLists.txt has no non-empty set($1 ...)" >&2; return 1; }
    printf '%s\n' "$names"
}

# has_tls <runner argv...>: whether the interpreter was built with OpenSSL, as it reports itself.
has_tls() {
    local probe answer
    probe="$(mktemp --suffix=.ki)"
    echo 'import("io").print(import("crypto").enabled)' > "$probe"
    answer="$(timeout "$KI_TIMEOUT" "$@" "$probe" < /dev/null 2>&1 | tr -d '\r')"
    rm -f "$probe"
    case "$answer" in
        True) return 0 ;;
        False) return 1 ;;
        *) echo "test_release.sh: cannot tell whether $* has TLS: crypto.enabled printed '$answer'" >&2; return 2 ;;
    esac
}

# run_suite <label> <runner argv...>   (the .ki path is appended to the runner); JOBS programs at a time.
# SKIP_GOLDENS, if set, is a newline-separated list of golden names not to run.
JOBS="${JOBS:-$(( ($(nproc) + 2) / 3 ))}"
run_suite() {
    local label="$1" s failures failed goldens=() errors=(); shift
    for s in tests/scripts/*.ki; do
        case "$label:$s" in *.exe:*/unit_sys_binary.ki) continue ;; esac   # drives cat, wc and od
        grep -qxF -- "$(basename "$s" .ki)" <<< "${SKIP_GOLDENS:-}" && continue
        [ ! -f "${s%.ki}.expected" ] || goldens+=("$s")
    done
    for s in tests/errors/*.ki; do
        # errors/inlinefn_* test the inlining of InlineFunction itself (its limits are compile errors only while
        # inlining is on), so they cannot pass in a KIRITO_NO_INLINE run; every other case must.
        case "${KIRITO_NO_INLINE:-}:$s" in ?*:tests/errors/inlinefn_*) continue ;; esac
        [ ! -f "${s%.ki}.experr" ] || errors+=("$s")
    done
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

# run_binary <binary> [runner argv...]: the suites against one interpreter, with the exclusions and the sanitizer
# environment its kind needs. A sanitizer build is recognised by its dist name (debug-asan, debug-tsan).
run_binary() {
    local bin="$1" label skip="" tls runner; shift
    label="$(basename "$bin")"
    runner=("$@" "$bin")
    # ThreadSanitizer maps a fixed shadow region at startup and aborts with "unexpected memory mapping" when
    # ASLR places the binary where it expects shadow to go, so it runs with ASLR off (setarch -R), as in the
    # gate. Without this the process exits before running a single test and EVERY case reports as failed.
    if [ "$label" = debug-tsan ] && command -v setarch >/dev/null 2>&1; then
        runner=(setarch "$(uname -m)" -R "$@" "$bin")
    fi
    has_tls "${runner[@]}"; tls=$?
    [ "$tls" -ne 2 ] || return 1
    if [ "$tls" -eq 1 ]; then
        skip="$(cmake_list tls_only_scripts)" || return 1
        echo "  skipped (built without OpenSSL, as in a KIRITO_ENABLE_TLS=OFF CMake build):" $skip
    elif [ "${bin%.exe}" != "$bin" ] || ! command -v python3 >/dev/null 2>&1 || ! command -v openssl >/dev/null 2>&1; then
        local pytls
        pytls="$(cmake_list python_tls_scripts)" || return 1
        echo "  skipped (they start a Python TLS server through a POSIX shell, which needs python3 and the openssl" \
             "command and is not what a Windows binary's sys.shell runs; tests/unit/test_net_tls.cpp covers the TLS client):" $pytls
        skip="$(printf '%s\n%s' "$skip" "$pytls")"
    fi
    case "$label" in
        debug-asan|debug-tsan)
            local nosan
            nosan="$(cmake_list no_sanitizer_scripts)" || return 1
            echo "  skipped (sanitizer build, as in the sanitized CMake presets: they exhaust file descriptors the" \
                 "sanitizer runtime needs, or pin the release recursion limit):" $nosan
            skip="$(printf '%s\n%s' "$skip" "$nosan")" ;;
    esac
    case "$label" in
        # The post-work gate's asan settings: a 256 MB stack (the recursion guard's frames are larger under ASan)
        # and leak detection on. abort_on_error makes a finding a signal, never an exit status of 1, which an
        # error case would accept.
        debug-asan)
            ( ulimit -s 262144 || exit 1
              SKIP_GOLDENS="$skip" ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=1" \
                  UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" run_suite "$label" "${runner[@]}" ) ;;
        debug-tsan)
            SKIP_GOLDENS="$skip" TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1" \
                run_suite "$label" "${runner[@]}" ;;
        *)  SKIP_GOLDENS="$skip" run_suite "$label" "${runner[@]}" ;;
    esac
}

rc=0

# explicit binary given on the command line
if [ "$#" -ge 1 ]; then
    bin="$1"; shift
    run_binary "$bin" "$@" || rc=1
    exit "$rc"
fi

# otherwise: every binary in dist/
shopt -s nullglob
found=0
for bin in dist/ki-linux-* dist/debug-asan dist/debug-tsan ; do
    [ -e "$bin" ] || continue
    found=1; echo "=== $(basename "$bin") ==="
    run_binary "$bin" || rc=1
done
for bin in dist/ki-windows-*.exe ; do
    found=1; echo "=== $(basename "$bin") ==="
    w="$(wine_runner "$bin")"
    if [ -n "$w" ]; then run_binary "$bin" "$w" || rc=1
    else echo "  FAIL: no runner — sudo apt-get install -y wine64, and tools/scripts/setup_x86.sh for x86"; rc=1; fi
done
[ "$found" -eq 0 ] && { echo "no dist/ki-* binaries found — run tools/scripts/build_all.sh first"; exit 1; }
exit "$rc"
