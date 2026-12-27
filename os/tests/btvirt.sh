#!/bin/bash
# Makes the emulated Bluetooth chip of BlueZ for the virtual machine.
# usage: btvirt.sh <work-directory> <output-directory>
set -euo pipefail
work=$(realpath "$1"); out=$(realpath "$2")
source=/home/orcinus/rocknix/sources/bluez/bluez-5.83.tar.xz
echo "$(cut -d' ' -f1 "$source.sha256")  $source" | sha256sum -c --quiet -
mkdir "$out/bluez"
tar -xJf "$source" -C "$out/bluez" --strip-components=1 --wildcards '*/emulator/*' '*/src/shared/*' '*/lib/*' '*/monitor/*' '*/src/eir.h'
docker run --rm --network none --user "$(id -u):$(id -g)" -v "$work/build:/build:ro" -v "$out:/work" -w /work/bluez \
    --entrypoint bash "$(cat /home/orcinus/GKD-Music-Player-build/locks/container.id)" -c '
    ln -s lib bluetooth
    # Only the numbers of eir.h are needed, not its functions.
    echo "typedef struct _GSList GSList; typedef int gboolean;" > glib.h
    /build/host/bin/aarch64-linux-gcc -std=gnu11 -O1 -w -static -D_GNU_SOURCE -DVERSION=\"5.83\" -I. -Ilib \
        emulator/{main,serial,server,vhci,btdev,bthost,smp,phy,le}.c lib/{bluetooth,hci,uuid}.c \
        src/shared/{ad,util,queue,crypto,ecc,mainloop,mainloop-notify,timeout-mainloop,io-mainloop}.c -o /work/btvirt'
rm -r "$out/bluez"
