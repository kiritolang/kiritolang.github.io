#!/bin/sh
# Kirito installer for Linux (Windows: install.ps1).
#
#   curl -fsSL https://raw.githubusercontent.com/kiritolang/kiritolang.github.io/main/tools/scripts/install.sh | sh
#
# Installs the `ki` interpreter and the `kpm` package manager into ~/.local/bin (no root needed),
# and creates the package directory ~/.kirito/packages (which `ki` puts on its import path, so
# packages installed by `kpm` are importable directly). An existing installation is replaced only by files
# that were downloaded completely, match the release's checksums and run.
#
# Options (pass after `| sh -s --` when piping, or directly when running the file):
#   --bin-dir DIR     where to install the `ki`/`kpm` launchers   (default: ~/.local/bin)
#   --ref REF         git branch or tag to fetch kpm.ki / build from   (default: main)
#   --from-source     build `ki` from source instead of downloading a release binary
# The environment variable KIRITO_BIN sets the default of --bin-dir.
set -eu

say()  { printf '\033[1;36m==>\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33mwarning:\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

REPO="kiritolang/kiritolang.github.io"
[ -n "${HOME:-}" ] || die "HOME is not set"
BIN_DIR="${KIRITO_BIN:-$HOME/.local/bin}"
KIRITO_HOME="$HOME/.kirito"
REF="main"
FROM_SOURCE=0

while [ $# -gt 0 ]; do
    case "$1" in
        --bin-dir|--ref)
            [ -n "${2:-}" ] || { echo "install.sh: $1 needs a value" >&2; exit 2; }
            if [ "$1" = "--ref" ]; then REF="$2"; else BIN_DIR="$2"; fi
            shift 2 ;;
        --from-source) FROM_SOURCE=1; shift ;;
        -h|--help) sed -n '2,16p' "$0" 2>/dev/null || echo "see the header of install.sh"; exit 0 ;;
        *) echo "install.sh: unknown option '$1'" >&2; exit 2 ;;
    esac
done

OS="$(uname -s)"
ARCH="$(uname -m)"
# A 32-bit system can run on a 64-bit kernel, which is all `uname` reports.
if [ "$ARCH" = "x86_64" ] && [ "$(getconf LONG_BIT 2>/dev/null || echo 64)" = "32" ]; then ARCH="i686"; fi
mkdir -p "$BIN_DIR" "$KIRITO_HOME/packages"
BIN_DIR="$(cd "$BIN_DIR" && pwd)"      # the launcher must work from any directory

# Everything is prepared next to its destination, so that each final `mv` is a rename, which is atomic: the
# bin directory and ~/.kirito may be on different filesystems, where `mv` copies over the old file in place
# (a failed or concurrent copy would leave a truncated kpm.ki where a working one was).
STAGE="$(mktemp -d "$BIN_DIR/.kirito-install.XXXXXX")"
KPM_STAGE="$(mktemp -d "$KIRITO_HOME/.kirito-install.XXXXXX")" || { rm -rf "$STAGE"; die "cannot write to $KIRITO_HOME"; }
trap 'rm -rf "$STAGE" "$KPM_STAGE"' EXIT
trap 'exit 1' HUP INT TERM

fetch() {  # fetch <url> <dest>
    if command -v curl >/dev/null 2>&1; then curl -fsSL "$1" -o "$2"
    elif command -v wget >/dev/null 2>&1; then wget -qO "$2" "$1"
    else die "need curl or wget to download files"; fi
}
sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1
    elif command -v openssl >/dev/null 2>&1; then openssl dgst -sha256 -r "$1" | cut -d' ' -f1
    else die "need sha256sum or openssl to verify the download"; fi
}

build_from_source() {
    say "building ki from source ($REPO@$REF)"
    command -v git   >/dev/null 2>&1 || die "git is required to build from source"
    command -v cmake >/dev/null 2>&1 || die "cmake is required to build from source"
    git clone --quiet --depth 1 --branch "$REF" "https://github.com/$REPO" "$STAGE/src" \
        || die "cannot fetch '$REF' of $REPO (is it a branch or tag?)"
    # TLS is needed for kpm (GitHub is HTTPS). Enable it when OpenSSL headers are present.
    tls="OFF"
    if [ -f /usr/include/openssl/ssl.h ] || ls /usr/include/*/openssl/ssl.h >/dev/null 2>&1; then tls="ON"; fi
    [ "$tls" = "ON" ] || warn "building without TLS: kpm cannot fetch from GitHub (install libssl-dev and re-run)"
    cmake -S "$STAGE/src" -B "$STAGE/build" -DCMAKE_BUILD_TYPE=Release -DKIRITO_ENABLE_TLS=$tls >/dev/null \
        || die "cannot configure the build (cmake's error is above; is a C++20 compiler installed?)"
    cmake --build "$STAGE/build" --target ki >/dev/null || die "the build of ki failed (the error is above)"
    mv "$STAGE/build/ki" "$STAGE/ki"
}

# Fails if there is no binary for this system or it cannot be fetched. One that was fetched but is not what
# the release lists is never installed.
download_release() {
    case "$OS/$ARCH" in
        Linux/x86_64|Linux/amd64) asset="ki-linux-x64" ;;
        Linux/i[3-6]86)           asset="ki-linux-x86" ;;
        *)                        return 1 ;;
    esac
    say "downloading $asset"
    release="https://github.com/$REPO/releases/latest/download"
    fetch "$release/$asset" "$STAGE/ki" || return 1
    fetch "$release/SHA256SUMS" "$STAGE/SHA256SUMS" || die "cannot fetch the checksums of the release"
    want="$(awk -v name="$asset" '{ sub(/^\*/, "", $2) } $2 == name { print $1 }' "$STAGE/SHA256SUMS")"
    [ -n "$want" ] || die "the release's SHA256SUMS does not list $asset"
    [ "$(sha256_of "$STAGE/ki")" = "$want" ] || die "$asset does not match the release's checksum; nothing was installed"
}

if [ "$FROM_SOURCE" = "1" ]; then
    build_from_source
elif ! download_release; then
    warn "no prebuilt binary for $OS/$ARCH (or download failed) — building from source"
    build_from_source
fi
chmod 0755 "$STAGE/ki"
"$STAGE/ki" --version >/dev/null 2>&1 || die "the new ki does not run on this system; nothing was installed"

fetch "https://raw.githubusercontent.com/$REPO/$REF/kpm/kpm.ki" "$KPM_STAGE/kpm.ki" \
    || die "cannot fetch kpm from '$REF' of $REPO; nothing was installed"
KPM_SELF="$KPM_STAGE/kpm.ki" "$STAGE/ki" "$KPM_STAGE/kpm.ki" help >/dev/null 2>&1 \
    || die "the downloaded kpm does not run; nothing was installed"

# KPM_SELF lets `kpm update-kpm` overwrite this kpm.ki; KPM_KI_PATH lets `kpm update-ki` replace the
# interpreter binary (kpm falls back to path.executable for the latter).
quoted() { printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"; }
cat > "$STAGE/kpm" <<EOF
#!/bin/sh
export KPM_SELF=$(quoted "$KIRITO_HOME/kpm.ki")
export KPM_KI_PATH=$(quoted "$BIN_DIR/ki")
exec "\$KPM_KI_PATH" "\$KPM_SELF" "\$@"
EOF
chmod 0755 "$STAGE/kpm"

say "installing ki and kpm"
mv -f "$KPM_STAGE/kpm.ki" "$KIRITO_HOME/kpm.ki"
mv -f "$STAGE/ki" "$BIN_DIR/ki"
mv -f "$STAGE/kpm" "$BIN_DIR/kpm"

say "Kirito installed:"
echo "    ki  -> $BIN_DIR/ki"
echo "    kpm -> $BIN_DIR/kpm   (packages: $KIRITO_HOME/packages)"
case ":$PATH:" in
    *":$BIN_DIR:"*) ;;
    *) warn "$BIN_DIR is not on your PATH — add this to your shell profile:"
       echo "    export PATH=\"$BIN_DIR:\$PATH\"" ;;
esac
echo "Try:  ki --help      |      kpm help"
