#!/bin/bash
# Host test of the packaged port: no network, synthetic audio, virtual display and sound.
# usage: run.sh <mx5kmusic.zip> <new-output-directory>
set -euo pipefail
[ $# = 2 ] || { echo "usage: ${0##*/} <mx5kmusic.zip> <new-output-directory>" >&2; exit 2; }
project=$(cd "$(dirname "$0")/../.." && pwd)
zip=$(realpath "$1")
mkdir "$2"
out=$(cd "$2" && pwd)
# The parts do not depend on each other, so each runs in a container of its own, at once.
pids=()
parts=(info scenarios browse transfer plumos zyperos knulli rocknix)
for part in "${parts[@]}"; do
  mkdir "$out/$part"
  docker run --rm --init --network none --user "$(id -u):$(id -g)" -e HOME=/tmp/home \
      -v "$project/portmaster:/port:ro" -v "$zip:/mx5kmusic.zip:ro" -v "$out/$part:/work" \
      gkd-portmaster-build:jammy python3 -B /port/tests/test_port.py "$part" > "$out/$part.txt" 2>&1 &
  pids+=($!)
done
failed=0
for i in "${!parts[@]}"; do
  wait "${pids[i]}" || { failed=1; echo "FAILED ${parts[i]}"; }
  cat "$out/${parts[i]}.txt"
done
exit "$failed"
