#!/bin/bash
# Cross-build the PortMaster edition into a new directory.
# usage: build.sh <source-archives> <new-output-directory>
set -euo pipefail
[ $# = 2 ] || { echo "usage: ${0##*/} <source-archives> <new-output-directory>" >&2; exit 2; }
project=$(cd "$(dirname "$0")/.." && pwd)
sources=$(cd "$1" && pwd)
mkdir "$2"
out=$(cd "$2" && pwd)

docker build -t gkd-portmaster-build:jammy "$project/portmaster" > "$out/image.log" 2>&1 ||
    { tail -40 "$out/image.log"; exit 1; }
docker run --rm gkd-portmaster-build:jammy dpkg-query -W > "$out/host-packages.tsv"
docker run --rm --network none --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$project:/project:ro" -v "$sources:/sources:ro" -v "$out:/out" \
    gkd-portmaster-build:jammy bash /project/portmaster/container-build.sh > "$out/build.log" 2>&1 ||
    { tail -60 "$out/build.log"; exit 1; }
cat "$out/stage/elf.txt"
