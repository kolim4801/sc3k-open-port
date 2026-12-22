#!/bin/sh
set -eu

usage() {
    printf '%s\n' 'Usage: sh tools/export-public-source.sh --out DIR [--ref REF] [--verify]' >&2
    exit 2
}

out=
ref=HEAD
verify=false
while [ "$#" -gt 0 ]; do
    case $1 in
        --out) [ "$#" -ge 2 ] && [ -n "$2" ] || usage; out=$2; shift 2 ;;
        --ref) [ "$#" -ge 2 ] && [ -n "$2" ] || usage; ref=$2; shift 2 ;;
        --verify) verify=true; shift ;;
        *) usage ;;
    esac
done
[ -n "$out" ] || usage
author_name=${GIT_AUTHOR_NAME:-sc3k-open-port Contributors}
author_email=${GIT_AUTHOR_EMAIL:-}
committer_name=${GIT_COMMITTER_NAME:-$author_name}
committer_email=${GIT_COMMITTER_EMAIL:-$author_email}
[ -n "$author_email" ] || { printf '%s\n' 'Set GIT_AUTHOR_EMAIL before exporting.' >&2; exit 2; }

if [ -e "$out" ] || [ -L "$out" ]; then
    [ -d "$out" ] && [ ! -L "$out" ] || { printf 'Output is not a directory: %s\n' "$out" >&2; exit 1; }
    [ -z "$(find "$out"/. ! -name . -prune -print)" ] || { printf 'Output directory is not empty: %s\n' "$out" >&2; exit 1; }
fi
out_parent=$(dirname "$out")
out_name=$(basename "$out")
mkdir -p "$out_parent"
out_parent=$(CDPATH='' cd "$out_parent" && pwd -P)
out="$out_parent/$out_name"
repo=$(CDPATH='' cd "$(dirname "$0")/.." && pwd -P)
work=$(mktemp -d "$out_parent/.sc3k-export.XXXXXXXX")
trap 'rm -rf "$work"' 0
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
mkdir "$work/tree"
git -C "$repo" archive --format=tar "$ref" > "$work/archive"
tar -xf "$work/archive" -C "$work/tree"
stage="$work/tree"

if [ "$verify" = true ]; then
    forbidden=$(find "$stage" \( -type f -o -type l \) \( -iname '*.sc3' -o -iname '*.ixf' -o -iname '*.dat' -o -iname '*.xa' -o -iname '*.exe' -o -iname '*.dll' -o -iname '*.sav' -o -iname '*.png' -o -iname '*.jpg' -o -iname '*.bmp' -o -iname '*.o' -o -iname '*.ali' \) -print)
    [ -z "$forbidden" ] || { printf 'Forbidden path in export: %s\n' "$forbidden" >&2; exit 1; }
    for required in README.md LICENSE LEGAL.md CREDITS.md THIRD_PARTY.md CHANGELOG.md CLEAN_ROOM.md; do
        [ -f "$stage/$required" ] || { printf 'Missing required file: %s\n' "$required" >&2; exit 1; }
    done
    grep -qx "SC3K_OPEN_PORT_CLEAN_ROOM_SOURCE" "$stage/CLEAN_ROOM.md" || { printf '%s\n' 'Missing clean-room marker' >&2; exit 1; }
fi

git -C "$stage" init -q -b main
git -C "$stage" add -f --all
GIT_AUTHOR_NAME="$author_name" \
GIT_AUTHOR_EMAIL="$author_email" \
GIT_COMMITTER_NAME="$committer_name" \
GIT_COMMITTER_EMAIL="$committer_email" \
    git -C "$stage" -c core.hooksPath=/dev/null commit -q -m 'Initial public source import (sc3k-open-port v0.1.0)'
if [ -d "$out" ]; then rmdir "$out"; fi
mv "$stage" "$out"
