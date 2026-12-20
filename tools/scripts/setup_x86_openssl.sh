#!/usr/bin/env bash
# setup_x86_openssl.sh — build the static 32-bit OpenSSL for Linux and Windows into .deps/ (cached).
# Needed by the release32/asan32 presets and the x86 release binaries. No arguments.
set -euo pipefail
[ "$#" -eq 0 ] || { echo "setup_x86_openssl.sh: takes no arguments" >&2; exit 2; }
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
tools/scripts/setup_x86.sh
PATH="$PWD/.deps/x86/bin:$PATH"
. tools/scripts/lib_openssl.sh
# The host's ar/ranlib handle 32-bit ELF, so only the compiler needs the x86 wrapper.
for t in ar ranlib; do ln -sf "$(command -v "$t")" ".deps/x86/bin/x86-linux-$t"; done
build_static_openssl linux-x86 linux-x86 x86-linux-
build_static_openssl win-x86 mingw i686-w64-mingw32-
