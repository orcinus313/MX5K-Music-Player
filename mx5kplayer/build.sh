#!/bin/bash
# Cross-build the player for aarch64. FFmpeg is only built the first time in an output directory.
# usage: build.sh <directory-with-ffmpeg-9.0.tar.xz> <output-directory>
set -euo pipefail
[ $# = 2 ] || { echo "usage: ${0##*/} <directory-with-ffmpeg-9.0.tar.xz> <output-directory>" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
sources=$(cd "$1" && pwd)
mkdir -p "$2"
out=$(cd "$2" && pwd)

docker build -t mx5kplayer-build:focal "$here" > "$out/image.log" 2>&1 || { tail -40 "$out/image.log"; exit 1; }
docker run --rm --network none --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$here:/project:ro" -v "$sources:/sources:ro" -v "$out:/out" \
    mx5kplayer-build:focal bash /project/container-build.sh > "$out/build.log" 2>&1 ||
    { grep -E 'error|Error' "$out/build.log" | head -40; tail -15 "$out/build.log"; exit 1; }
grep -E 'warning:' "$out/build.log" | sort -u | head -20 || true
cat "$out/stage/elf.txt"
