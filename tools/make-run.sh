#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Usage: tools/make-run.sh sc3k-open-port-VER-linux-ARCH.tar.gz OUT.run
set -eu
RUN_TMP=${TMPDIR:-/var/tmp}
die() { printf 'make-run: %s\n' "$*" >&2; exit 1; }
[ "$#" -eq 2 ] || die 'expected TARBALL OUT.run'
case $1 in /*) tb=$1 ;; *) tb=$PWD/$1 ;; esac
case $2 in /*) run=$2 ;; *) run=$PWD/$2 ;; esac
[ -f "$tb" ] || die "missing tarball: $tb"
[ "$tb" != "$run" ] || die 'input and output must differ'
# shellcheck disable=SC3013 # Linux test supports inode identity.
if [ -e "$run" ] && [ "$run" -ef "$tb" ]; then die 'input and output must differ'; fi
base=${tb##*/}
base=${base%.tar.gz}
case $base in
    sc3k-open-port-*-linux-x86_64) arch=x86_64 ;;
    sc3k-open-port-*-linux-aarch64) arch=aarch64 ;;
    *) die "unexpected tarball name: $base" ;;
esac
ver=${base#sc3k-open-port-}
ver=${ver%-linux-"$arch"}
case $ver in ''|[!0-9]*|*[!A-Za-z0-9._+-]*) die 'invalid version' ;; esac
case $tb in *.tar.gz) ;; *) die 'expected .tar.gz input' ;; esac
hash() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum < "$1"
    elif command -v shasum >/dev/null 2>&1; then
        shasum -a 256 < "$1"
    else
        die 'sha256sum or shasum is required'
    fi
}
sha=$(hash "$tb")
sha=${sha%% *}
mkdir -p "$RUN_TMP"
work=$(mktemp -d "$RUN_TMP/sc3k-open-port-make-run.XXXXXX")
pending=
cleanup() {
    rm -rf "$work"
    [ -z "$pending" ] || rm -f "$pending"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
cat > "$work/header" <<HDR
#!/bin/sh
# SC3K Open Port v$ver, Linux $arch
# Default: show installer help. CLI: sh $base.run --engine-only | --data-dir DIR
set -eu
ARCH='$arch'
VERSION='$ver'
EXPECTED_SHA256='$sha'
PAYLOAD_LINE=@PAYLOAD_LINE@
HDR
cat >> "$work/header" <<'HDR'
HOST_ARCH=$(uname -m)
case $HOST_ARCH in amd64) HOST_ARCH=x86_64 ;; arm64) HOST_ARCH=aarch64 ;; esac
if [ "$HOST_ARCH" != "$ARCH" ] && [ "${SC3K_IGNORE_ARCH:-0}" != 1 ]; then
    printf 'ERROR: Installer requires %s; host is %s.\n' "$ARCH" "$HOST_ARCH" >&2
    printf 'Download the matching installer at https://goodoldgames.dev/en/page/simcity-3000\n' >&2
    exit 1
fi
RUN_TMP=${TMPDIR:-/var/tmp}
mkdir -p "$RUN_TMP"
WORK_DIR=$(mktemp -d "$RUN_TMP/sc3k-open-port-installer.XXXXXX")
cleanup() { rm -rf "$WORK_DIR"; }
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
LC_ALL=C tail -n +"$PAYLOAD_LINE" -- "$0" > "$WORK_DIR/payload.tar.gz"
if command -v sha256sum >/dev/null 2>&1; then
    ACTUAL_SHA=$(sha256sum < "$WORK_DIR/payload.tar.gz")
elif command -v shasum >/dev/null 2>&1; then
    ACTUAL_SHA=$(shasum -a 256 < "$WORK_DIR/payload.tar.gz")
else
    printf 'ERROR: Install sha256sum or shasum to verify the payload.\n' >&2
    exit 1
fi
ACTUAL_SHA=${ACTUAL_SHA%% *}
if [ "$ACTUAL_SHA" != "$EXPECTED_SHA256" ]; then
    printf 'ERROR: Payload SHA-256 mismatch.\n' >&2
    exit 1
fi
tar xzf "$WORK_DIR/payload.tar.gz" -C "$WORK_DIR"
PKG_DIR="$WORK_DIR/sc3k-open-port-$VERSION-linux-$ARCH"
if [ "$#" -eq 0 ]; then
    sh "$PKG_DIR/install" --help
else
    sh "$PKG_DIR/install" "$@"
fi
exit 0
__PAYLOAD_BELOW__
HDR
n=$(( $(wc -l < "$work/header") + 1 ))
pending=$(mktemp "$run.XXXXXX")
sed "s/@PAYLOAD_LINE@/$n/" "$work/header" > "$pending"
cat "$tb" >> "$pending"
tail -n +"$n" "$pending" > "$work/check.tar.gz"
actual=$(hash "$work/check.tar.gz")
[ "${actual%% *}" = "$sha" ] || die 'payload check failed'
chmod 755 "$pending"
mv -fT "$pending" "$run"
pending=
printf 'make-run: %s (sha256 %s)\n' "$run" "$sha"
