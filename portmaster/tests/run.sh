#!/bin/bash
# Host test of the packaged port: no network, synthetic audio, virtual display and sound.
# usage: run.sh <mx5kmusic.zip> <new-output-directory>
set -euo pipefail
[ $# = 2 ] || { echo "usage: ${0##*/} <mx5kmusic.zip> <new-output-directory>" >&2; exit 2; }
project=$(cd "$(dirname "$0")/../.." && pwd)
zip=$(realpath "$1")
mkdir "$2"
out=$(cd "$2" && pwd)
docker run --rm --init --network none --user "$(id -u):$(id -g)" -e HOME=/tmp/home \
    -v "$project/portmaster:/port:ro" -v "$zip:/mx5kmusic.zip:ro" -v "$out:/work" \
    gkd-portmaster-build:jammy python3 -B /port/tests/test_port.py
