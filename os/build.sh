#!/bin/bash
# Builds MX5K OS without the network, from sources that are here already.
# usage: build.sh <work-directory> [make target]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$1"; work=$(cd "$1" && pwd)
base=/home/orcinus/GKD-Music-Player-build
exfat=/home/orcinus/rocknix/sources/exfatprogs/exfatprogs-1.4.2.tar.xz
linux=/home/orcinus/rocknix/sources/linux/linux-7.3.5.tar.xz
if [ ! -e "$work/dl/done" ]; then
    mkdir -p "$work/dl/linux" "$work/dl/mx5k-ebur128" "$work/src/exfatprogs"
    cp -rn "$base/phase4c/downloads/." "$base/replaygain/downloads/." "$work/dl/"
    cp -n "$linux" "$work/dl/linux/"
    cp -n "$work/dl/gkd-libebur128/gkd-libebur128-1.2.6.tar.gz" "$work/dl/mx5k-ebur128/mx5k-ebur128-1.2.6.tar.gz"
    echo "8f293f83d54f0b7b9be56863ebc5e4ea79d73e530b4ae55c572be97ef39f0990  $work/dl/linux/linux-7.3.5.tar.xz" | sha256sum -c -
    echo "$(cut -d' ' -f1 "$exfat.sha256")  $exfat" | sha256sum -c -
    tar -xJf "$exfat" -C "$work/src/exfatprogs" --strip-components=1
    touch "$work/dl/done"
fi
# The programs of the chip for Bluetooth and Wi-Fi, from the stock system of the user's own device: like the loader not
# for others, so they are not kept in this repository. The chip says itself which of the two for Wi-Fi it needs.
firmware=$work/src/firmware
from=usr/lib/kernel-overlays/base/lib/firmware
files="bcm4345c0.hcd:BCM4345C0.hcd fw_bcm43455c0_ag.bin:brcmfmac43455-sdio.bin fw_bcm43456c5_ag.bin:brcmfmac43456-sdio.bin nvram_ap6256.txt:nvram_ap6256.txt"
missing=0; for file in $files; do [ -e "$firmware/${file#*:}" ] || missing=1; done
if [ $missing = 1 ]; then
    mkdir -p "$firmware"
    stock=$(mktemp -d "$work/stock-XXXXXX")
    mcopy -i /home/orcinus/gkd350h-work/stock/p1.img ::/SYSTEM "$stock/SYSTEM"
    unsquashfs -q -n -d "$stock/out" "$stock/SYSTEM" $(for file in $files; do echo "$from/${file%%:*}"; done)
    for file in $files; do cp "$stock/out/$from/${file%%:*}" "$firmware/${file#*:}"; done
    rm -r "$stock"
fi
(cd "$firmware" && sha256sum -c "$here/board/firmware.sha256")
mkdir -p "$work/build"
docker run --rm --network none --user "$(id -u):$(id -g)" -e HOME=/tmp -e TZ=UTC -e LC_ALL=C \
    -v "$base/src/buildroot-2026.08.2:/buildroot:ro" -v "$base/src/host-cmake/cmake/data:/cmake:ro" \
    -v "$here:/project:ro" -v "$work/build:/build" -v "$work/dl:/dl" -v "$work/src:/src:ro" \
    -v /home/orcinus/GKD-DAP-build/phase3c-2/assets:/assets:ro \
    --entrypoint bash "$(cat "$base/locks/container.id")" -c '
        set -eu
        cd /buildroot
        [ -e /build/.config ] && [ /build/.config -nt /project/br2/configs/mx5kos_defconfig ] ||
            make O=/build BR2_EXTERNAL=/project/br2 BR2_DL_DIR=/dl mx5kos_defconfig
        # The newer exfatprogs needs a library of util-linux, which Buildroot does not know.
        make O=/build BR2_DL_DIR=/dl BR2_CMAKE=/cmake/bin/cmake util-linux
        make O=/build BR2_DL_DIR=/dl BR2_CMAKE=/cmake/bin/cmake EXFATPROGS_OVERRIDE_SRCDIR=/src/exfatprogs $1
    ' build "${2:-all}"
