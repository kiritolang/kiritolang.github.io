#!/usr/bin/env bash
# Build the shippable `ki` binaries into dist/ — Release, with HTTPS/TLS enabled and linked as
# statically as possible:
#
#   dist/ki-linux-x64        native gcc + the system OpenSSL; OpenSSL/libstdc++/libgcc are static,
#                            only glibc stays dynamic (a fully -static glibc breaks DNS resolution,
#                            which the net module needs).
#   dist/ki-windows-x64.exe  mingw-w64 cross-compile + a from-source static OpenSSL — fully static,
#                            a standalone .exe with no DLL dependencies.
#   dist/ki-linux-x86        the same pair for 32-bit x86 (any CPU with SSE2), from the toolchain that
#   dist/ki-windows-x86.exe  tools/scripts/setup_x86.sh provisions; both link a from-source static OpenSSL.
#   dist/debug-asan          native gcc, Debug + AddressSanitizer/UBSan, dynamically linked and
#                            unstripped (-g). NOT a shippable binary — a sanitizer-instrumented
#                            interpreter for third-party automated testing (no TLS). No tests run here.
#   dist/debug-tsan          the same, with ThreadSanitizer (data-race + deadlock detection).
#
# Prerequisites (Debian/Ubuntu/WSL):
#   sudo apt-get update
#   sudo apt-get install -y build-essential cmake ninja-build git perl libssl-dev mingw-w64 wine64
#
# The Windows OpenSSL is built once and cached under .deps/, so re-running only recompiles `ki`.
# This is the only release-build path — the project has no CI; upload dist/* to a GitHub Release
# (tagged with the bare version, e.g. 1.6.1) by hand.

set -euo pipefail
[ "$#" -eq 0 ] || { echo "build_all.sh: takes no arguments (got '$1'); see the header of $0" >&2; exit 2; }
cd "$(dirname "$0")/../.."
# Fail fast with an actionable message if the native toolchain is missing or too old (the Windows
# cross-toolchain / OpenSSL are validated by their own steps below). See tools/versions.env.
tools/scripts/check_env.sh --quiet
ROOT="$PWD/.deps"
JOBS="$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"  # autodetected core count
mkdir -p "$ROOT" dist
# shellcheck source=tools/scripts/lib_openssl.sh
. tools/scripts/lib_openssl.sh

# build_ki <output-name> <cmake args...>
build_ki() {
    local out="$1"; shift
    local dir="$ROOT/build-$out"; rm -rf "$dir"
    cmake -S . -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DKIRITO_ENABLE_TLS=ON -DOPENSSL_USE_STATIC_LIBS=ON "$@"
    cmake --build "$dir" --target ki -j "$JOBS"
    cp "$dir/ki" "dist/$out" 2>/dev/null || cp "$dir/ki.exe" "dist/$out"
    echo "built dist/$out"
}

# build_ki_san <output-name> <sanitize-spec> — a Debug, sanitizer-instrumented `ki` for third-party
# automated testing (NOT a shippable binary): dynamically linked, unstripped (-g), no TLS, with the
# same hardened warning set and sanitizer flags as the `asan`/`tsan` CMake presets. Only builds — the
# .ki suites are run against it by tools/scripts/test_release.sh.
build_ki_san() {
    local out="$1" san="$2"
    local dir="$ROOT/build-$out"; rm -rf "$dir"
    local warn="-Wall -Wextra -Wformat=2 -Wconversion -Wpointer-arith -Wpedantic -Werror -fstack-protector-all -Wreorder -Wunused -Wshadow"
    cmake -S . -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
        -DCMAKE_CXX_FLAGS="-O1 -g -fno-omit-frame-pointer -fsanitize=$san -fno-sanitize-recover=all $warn" \
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=$san"
    cmake --build "$dir" --target ki -j "$JOBS"
    cp "$dir/ki" "dist/$out"
    echo "built dist/$out"
}

# --- Linux x86_64 (host) ---
build_ki ki-linux-x64 -DCMAKE_EXE_LINKER_FLAGS="-s"

# --- Linux x86_64 sanitizer builds (Debug; NOT shipped — for third-party automated testing) ---
build_ki_san debug-asan address,undefined
build_ki_san debug-tsan thread

# --- Windows x86_64 via mingw-w64 ---
command -v x86_64-w64-mingw32-g++ >/dev/null 2>&1 ||
    { echo "build_all.sh: x86_64-w64-mingw32-g++ not found (sudo apt-get install -y mingw-w64)" >&2; exit 1; }
build_static_openssl win-x64 mingw64 x86_64-w64-mingw32-
build_ki ki-windows-x64.exe \
    -DCMAKE_SYSTEM_NAME=Windows \
    -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
    -DOPENSSL_ROOT_DIR="$ROOT/ssl-win-x64" \
    -DCMAKE_EXE_LINKER_FLAGS="-s -static"

# --- 32-bit x86, both systems ---
tools/scripts/setup_x86_openssl.sh
build_ki ki-linux-x86 -DCMAKE_TOOLCHAIN_FILE="$PWD/tools/cmake/linux-x86.cmake" \
    -DCMAKE_SKIP_BUILD_RPATH=ON -DCMAKE_EXE_LINKER_FLAGS="-s"
build_ki ki-windows-x86.exe -DCMAKE_TOOLCHAIN_FILE="$PWD/tools/cmake/windows-x86.cmake" \
    -DCMAKE_EXE_LINKER_FLAGS="-s -static"

echo "=================================================================="
ls -la dist/ | grep -E 'ki-|debug-' || echo "(no binaries produced)"
file dist/ki-* dist/debug-* 2>/dev/null || true
