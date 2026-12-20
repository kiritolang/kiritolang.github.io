#!/usr/bin/env bash
# setup_x86.sh — provision the 32-bit x86 toolchains Kirito is built and tested with, WITHOUT root.
#
# Installs into .deps/x86/ (git-ignored; nothing outside the repository is touched):
#   bin/x86-linux-{gcc,g++}        the host g++ targeting 32-bit Linux
#   bin/i686-w64-mingw32-*         mingw-w64 targeting 32-bit Windows (posix threads)
#   bin/wine-x86                   runs a 32-bit .exe under the host's 64-bit Wine
#
# Packages come from the distribution's own signed archive (`apt-get download`) at the versions pinned in
# tools/versions.env, and are unpacked rather than installed, because `apt-get install` needs root and
# enabling the i386 architecture changes the whole system.
#
# Usage:  tools/scripts/setup_x86.sh            provision (a no-op when already provisioned and working)
#         tools/scripts/setup_x86.sh --check    only verify; never downloads
# Exit:   0 ready · 1 provisioning or verification failed · 2 bad usage or unsupported host
set -euo pipefail

CHECK_ONLY=0
for arg in "$@"; do
    case "$arg" in
        --check)   CHECK_ONLY=1 ;;
        -h|--help) sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "setup_x86.sh: unknown argument '$arg' (try --help)" >&2; exit 2 ;;
    esac
done

cd "$(dirname "${BASH_SOURCE[0]}")/../.."
X86="$PWD/.deps/x86"
ROOT="$X86/root"
STAMP="$X86/.provisioned"
# shellcheck disable=SC1091
. tools/versions.env

die() { echo "setup_x86.sh: $*" >&2; exit 1; }

# --- verification: compile AND run. The probe throws a C++ exception across a frame and a thread: a
# toolchain that links the wrong crtbegin.o builds fine and then aborts on every throw. ---------------
verify() {
    local tmp out; tmp="$(mktemp -d)"
    trap 'rm -rf "$tmp"' RETURN
    cat > "$tmp/probe.cpp" <<'EOF'
#include <cfloat>
#include <iostream>
#include <stdexcept>
#include <thread>
static_assert(sizeof(void*) == 4 && FLT_EVAL_METHOD == 0);
int thrower(int n) { if (n == 0) throw std::runtime_error("x"); return thrower(n - 1) + 1; }
int main() {
    int caught = 0;
    auto body = [&] { try { thrower(5); } catch (const std::exception&) { ++caught; } };
    body();
    std::thread(body).join();
    std::cout << "caught " << caught << "\n";
}
EOF
    "$X86/bin/x86-linux-g++" -std=c++20 -O1 -msse2 -mfpmath=sse "$tmp/probe.cpp" -pthread \
        -static-libgcc -static-libstdc++ -o "$tmp/probe" || { echo "x86 Linux compiler does not work" >&2; return 1; }
    out="$("$tmp/probe")" || true
    [ "$out" = "caught 2" ] || { echo "x86 Linux program misbehaves (got '$out', expected 'caught 2')" >&2; return 1; }

    "$X86/bin/i686-w64-mingw32-g++" -std=c++20 -O1 -msse2 -mfpmath=sse "$tmp/probe.cpp" -static \
        -o "$tmp/probe.exe" || { echo "x86 Windows compiler does not work" >&2; return 1; }
    out="$("$X86/bin/wine-x86" "$tmp/probe.exe" 2>/dev/null | tr -d '\r')" || true
    [ "$out" = "caught 2" ] || { echo "x86 Windows program misbehaves under Wine (got '$out', expected 'caught 2')" >&2; return 1; }
}

wanted="$X86_PACKAGES_AMD64 $X86_PACKAGES_I386"
if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$wanted" ]; then
    verify || die "the toolchain in $X86 is broken — delete that directory and re-run"
    echo "x86 toolchains ready: $X86/bin"
    exit 0
fi
[ "$CHECK_ONLY" -eq 0 ] || die "not provisioned (or provisioned from other pins) — run tools/scripts/setup_x86.sh"

# --- host preconditions ---------------------------------------------------------------------------
[ "$(uname -s)/$(uname -m)" = "Linux/x86_64" ] || { echo "setup_x86.sh: needs an x86_64 Linux host" >&2; exit 2; }
for tool in apt-get dpkg-deb dpkg-query g++ x86_64-w64-mingw32-g++; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "setup_x86.sh: '$tool' not found — needs Debian/Ubuntu with: build-essential mingw-w64" >&2; exit 2; }
done
[ -x /usr/lib/wine/wine64 ] || { echo "setup_x86.sh: Wine not found — sudo apt-get install -y wine64" >&2; exit 2; }

# The unpacked 32-bit libraries extend the INSTALLED compilers, so the versions must match exactly.
require_version() {
    local have; have="$(dpkg-query -W -f '${Version}' "$1" 2>/dev/null || true)"
    [ "$have" = "$2" ] || die "installed $1 is '${have:-missing}', but tools/versions.env pins $2 — update one to match"
}
require_version g++-13 "$X86_HOST_GXX"
require_version libwine "$X86_HOST_WINE"

# --- download (signed by the archive) and unpack --------------------------------------------------
rm -rf "$X86"
mkdir -p "$X86/debs" "$X86/bin" "$ROOT" "$X86/apt/state/lists/partial" "$X86/apt/cache/archives/partial"
APT=(-o "Dir::State=$X86/apt/state" -o "Dir::State::status=/var/lib/dpkg/status" -o "Dir::Cache=$X86/apt/cache"
     -o APT::Architecture=amd64 -o APT::Architectures::=amd64 -o APT::Architectures::=i386)
echo "fetching package lists ..."
apt-get "${APT[@]}" -qq update || die "could not fetch the package lists (network?)"
specs=()
for p in $X86_PACKAGES_AMD64; do specs+=("$p"); done
for p in $X86_PACKAGES_I386;  do specs+=("${p%%=*}:i386=${p#*=}"); done
echo "downloading ${#specs[@]} packages ..."
( cd "$X86/debs" && apt-get "${APT[@]}" -qq download "${specs[@]}" ) ||
    die "a pinned package is unavailable — the archive may have moved on; update the X86_* pins in tools/versions.env"
for deb in "$X86"/debs/*.deb; do dpkg-deb -x "$deb" "$ROOT"; done

# --- repair what assumed installation at / ---------------------------------------------------------
sed -i "s#/usr/lib32/libc_nonshared.a#$ROOT/usr/lib32/libc_nonshared.a#" "$ROOT/usr/lib32/libc.so"
for link in "$ROOT"/usr/lib32/*.so; do
    if [ -L "$link" ] && [ ! -e "$link" ]; then
        target="/usr/lib32/$(basename "$(readlink "$link")")"
        [ -e "$target" ] && ln -sf "$target" "$link"
    fi
done

# --- compiler and runner entry points --------------------------------------------------------------
gcc32="$ROOT/usr/lib/gcc/x86_64-linux-gnu/13/32"
multi="/usr/include/x86_64-linux-gnu"
wrap() { printf '#!/bin/sh\n%s\n' "$2" > "$X86/bin/$1"; chmod +x "$X86/bin/$1"; }
linux_flags="-m32 -idirafter $multi -idirafter $ROOT$multi -idirafter $ROOT/usr/include -B$gcc32 -L$gcc32 -B$ROOT/usr/lib32 -L$ROOT/usr/lib32"
wrap x86-linux-gcc "exec gcc-13 $linux_flags \"\$@\""
wrap x86-linux-g++ "exec g++-13 -isystem $ROOT$multi/c++/13/32 $linux_flags \"\$@\""

# No -B for mingw: it would find the CRT's own crtbegin.o before GCC's, which never registers the
# exception tables (every throw then aborts).
mingw="$ROOT/usr/i686-w64-mingw32"
for tool in gcc g++; do
    wrap "i686-w64-mingw32-$tool" "PATH=$ROOT/usr/bin:\$PATH exec $ROOT/usr/bin/i686-w64-mingw32-$tool-posix -idirafter $mingw/include -idirafter /usr/share/mingw-w64/include -L$mingw/lib \"\$@\""
done
for tool in ar ranlib windres strip nm objdump dlltool ld as; do
    ln -s "$ROOT/usr/bin/i686-w64-mingw32-$tool" "$X86/bin/i686-w64-mingw32-$tool"
done

# 64-bit Wine runs 32-bit programs itself (WoW64); all it lacks is the 32-bit DLL set. WINEDLLPATH adds
# that without modifying the system Wine, and a private prefix leaves the user's ~/.wine alone.
mkdir -p "$X86/wine"
cp -r /usr/lib/x86_64-linux-gnu/wine/. "$X86/wine/"
cp -r "$ROOT/usr/lib/i386-linux-gnu/wine/i386-windows/." "$X86/wine/i386-windows/"
wrap wine-x86 "WINEPREFIX=\"\${WINEPREFIX:-$X86/wineprefix}\" WINEDLLPATH=$X86/wine WINEDEBUG=\"\${WINEDEBUG:--all}\" exec /usr/lib/wine/wine64 \"\$@\""

rm -rf "$X86/debs" "$X86/apt" "$ROOT/usr/lib/i386-linux-gnu/wine"   # its DLLs now live in $X86/wine
"$X86/bin/wine-x86" wineboot -i >/dev/null 2>&1 || die "Wine could not create its prefix in $X86/wineprefix"
verify || die "the toolchain was provisioned but does not work (see above)"
printf '%s' "$wanted" > "$STAMP"
echo "x86 toolchains ready: $X86/bin"
