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
# The program of the Bluetooth chip, from the stock system of the user's own device: like the loader not for others,
# so it is not kept in this repository.
hcd=$work/src/firmware/BCM4345C0.hcd
if [ ! -e "$hcd" ]; then
    mkdir -p "$work/src/firmware"
    stock=$(mktemp -d "$work/stock-XXXXXX")
    mcopy -i /home/orcinus/gkd350h-work/stock/p1.img ::/SYSTEM "$stock/SYSTEM"
    unsquashfs -q -n -d "$stock/out" "$stock/SYSTEM" usr/lib/kernel-overlays/base/lib/firmware/bcm4345c0.hcd
    cp "$stock/out/usr/lib/kernel-overlays/base/lib/firmware/bcm4345c0.hcd" "$hcd"
    rm -r "$stock"
fi
echo "9b0e748ceec2f57b68b9ea86263a1b7f5536228fed18937163d991516fb22323  $hcd" | sha256sum -c -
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
