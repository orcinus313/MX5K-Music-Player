#!/bin/bash
# Test the ZIP without a device: the arm64 player under QEMU, with a virtual screen and sound server.
# It tells nothing about the sound, the screen or the sleep of a real device.
# usage: run.sh <mx5kplayer.zip> <new-output-directory> [part...]
set -euo pipefail
[ $# -ge 2 ] || { echo "usage: ${0##*/} <mx5kplayer.zip> <new-output-directory> [part...]" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
zip=$(realpath "$1")
mkdir -p "$2"
out=$(cd "$2" && pwd)
shift 2
parts=("$@")
[ $# -gt 0 ] || parts=(first keys sound queue tags places levels boost themes device sleep drift starve restart once mended fixed awake printed panel wake transfer picture held)
# The parts do not depend on each other, so each runs in a container of its own, at once.
pids=()
for part in "${parts[@]}"; do
  place=${part//:/-}
  mkdir "$out/$place"
  docker run --rm --init --network none --user "$(id -u):$(id -g)" -e HOME=/tmp/home \
      --tmpfs "/work/root:uid=$(id -u),gid=$(id -g)" -v "$here:/tests:ro" -v "$zip:/port.zip:ro" -v "$out/$place:/work" \
      mx5kplayer-build:focal python3 -B /tests/test.py "$part" > "$out/$place.txt" 2>&1 &
  pids+=($!)
done
failed=0
for i in "${!parts[@]}"; do
  wait "${pids[i]}" || { failed=1; echo "FAILED ${parts[i]}"; }
  cat "$out/${parts[i]//:/-}.txt"
done
exit "$failed"
