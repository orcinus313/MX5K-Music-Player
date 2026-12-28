#!/bin/bash
# Tests an image without a device. Each part has a machine and a card of its own, so they run at once.
# usage: run.sh <work-directory> <image> <new-output-directory> [boot|sound|gain|clear|bluetooth|known|nochip|battery|dac|port|wifi|level ...]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
work=$(realpath "$1"); image=$(realpath "$2"); mkdir "$3"; out=$(realpath "$3"); shift 3
[ $# -gt 0 ] || set -- boot sound gain clear bluetooth known nochip battery dac port wifi level
base=/home/orcinus/GKD-Music-Player-build
host=$(cat "$base/locks/container.id")
me=$(id -u):$(id -g)
docker run --rm --network none --user "$me" -v "$here:/tests:ro" -v "$out:/work" mx5kplayer-build:focal python3 -B /tests/songs.py
docker run --rm --network none --user "$me" -v "$here:/tests:ro" -v "$work/build:/build:ro" -v "$out:/work" --entrypoint /build/host/bin/aarch64-linux-g++ \
    "$host" -std=gnu++17 -O1 -Wall /tests/helper.cpp -o /work/helper -lasound -static-libstdc++ -static-libgcc
docker run --rm --network none --user "$me" -v "$here:/tests:ro" -v "$work/build:/build:ro" -v "$out:/work" --entrypoint /build/host/bin/aarch64-linux-g++ \
    "$host" -std=gnu++17 -O1 -Wall -shared -fPIC /tests/tap.cpp -o /work/tap.so -lasound -ldl
case " $* " in *" bluetooth "*|*" known "*)
    bash "$here/btvirt.sh" "$work" "$out"
    docker run --rm --network none --user "$me" -v "$here:/tests:ro" -v "$work/build:/build:ro" -v "$out:/work" --entrypoint bash "$host" -c '
        r=/build/host/aarch64-buildroot-linux-musl/sysroot/usr
        /build/host/bin/aarch64-linux-g++ -std=gnu++17 -O1 -Wall -I$r/include/dbus-1.0 -I$r/lib/dbus-1.0/include /tests/phone.cpp -o /work/phone -ldbus-1';;
esac
mkdir "$out/disk"; cp -r "$here/start" "$out/helper" "$out/tap.so" "$out/songs" "$out/wanted" $(ls "$out/btvirt" "$out/phone" 2>/dev/null) "$out/disk/"; chmod +x "$out/disk/start"
pids=()
for part in "$@"; do
    (
        place=$out/$part; mkdir "$place" "$place/out"
        cp --sparse=always "$image" "$place/card"; truncate -s 2560M "$place/card"
        truncate -s 512M "$place/extra"; mke2fs -q -t ext4 -d "$out/disk" "$place/extra"
        docker run --rm --init --network none --user "$me" -v "$here:/tests:ro" -v "$work/build/images:/images:ro" -v "$place:/work" --entrypoint python3 \
            "$host" -B /tests/vm.py "$part"
        for name in $(debugfs -R 'ls -p /' "$place/extra" 2>/dev/null | cut -d/ -f6 | grep -E '^(given|heard|written|screenshot|record|jack|control)'); do
            debugfs -R "rdump /$name $place/out" "$place/extra" 2>/dev/null
        done
        rm "$place/card" "$place/extra"
        ln -s ../songs "$place/songs"; ln -s ../wanted "$place/wanted"
        case $part in sound|gain|known|dac|port)
            docker run --rm --network none --user "$me" -v "$here:/tests:ro" -v "$out:$out" -v "$place:/work" -v "$out/songs:/songs:ro" -v "$out/wanted:/wanted:ro" \
                mx5kplayer-build:focal python3 -B /tests/check.py "$part";;
        esac
    ) > "$out/$part.txt" 2>&1 &
    pids+=($!)
done
failed=0
for part in "$@"; do
    wait "${pids[0]}" || { failed=1; echo "FAILED $part"; }
    pids=("${pids[@]:1}")
    grep -E '^PASS|Error|error' "$out/$part.txt" || tail -5 "$out/$part.txt"
done
exit $failed
