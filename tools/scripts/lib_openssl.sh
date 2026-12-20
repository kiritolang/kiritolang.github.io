#!/usr/bin/env bash
# lib_openssl.sh — sourced, not run. The one recipe for the static OpenSSL that release binaries and the
# x86 presets link, used by build_all.sh and setup_x86_openssl.sh.
#
#   build_static_openssl <name> <configure-target> <cross-prefix> [extra Configure args...]
#
# Builds into .deps/ssl-<name> once and reuses it afterwards. The caller's cwd must be the repository root.

OPENSSL_TAG="openssl-3.3.2"

build_static_openssl() {
    if [ "$#" -lt 3 ]; then
        echo "build_static_openssl: expected <name> <configure-target> <cross-prefix> [args...]" >&2; return 2
    fi
    local name="$1" target="$2" cross="$3"; shift 3
    local deps="$PWD/.deps" jobs; jobs="$(nproc 2>/dev/null || echo 1)"
    local pfx="$deps/ssl-$name" src="$deps/openssl" b="$deps/build-ssl-$name"
    [ -f "$pfx/lib/libssl.a" ] && { echo "openssl[$name]: cached"; return 0; }
    command -v "${cross}gcc" >/dev/null 2>&1 || { echo "openssl[$name]: compiler '${cross}gcc' not found" >&2; return 1; }
    mkdir -p "$deps"
    [ -d "$src" ] || git clone --depth 1 -b "$OPENSSL_TAG" https://github.com/openssl/openssl "$src" || return 1
    rm -rf "$b"; cp -r "$src" "$b"
    ( set -e; cd "$b"
      ./Configure "$target" no-shared no-tests no-docs --libdir=lib \
          --cross-compile-prefix="$cross" --prefix="$pfx" "$@" >/dev/null
      # OpenSSL's generated Makefile carries a self-regeneration rule that fires (regenerating, then
      # exiting 1 with "Please run the same make command again") whenever it judges a build input
      # newer than the Makefile — which happens with the fresh copy+configure timestamps under a
      # parallel make, and is environment-dependent (mtime granularity / make version). Touch the
      # freshly generated Makefile so it's definitively newest, then build; re-run once as the
      # OpenSSL-blessed fallback in case the rule still fires. A genuine build error still fails the
      # second pass.
      touch Makefile
      make -j"$jobs" >/dev/null 2>&1 || make -j"$jobs" >/dev/null
      make install_sw >/dev/null ) || { echo "openssl[$name]: build failed (tree kept in $b)" >&2; return 1; }
    rm -rf "$b"
    echo "openssl[$name]: built"
}
