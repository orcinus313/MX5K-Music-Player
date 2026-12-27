#!/bin/bash
# Puts the results of build.sh together into an image for a microSD card. Writes to no card.
# The loader is that of the stock firmware, from a copy of the user's own device: the image is not for others.
# usage: mkimage.sh <work-directory> <new-image>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
images=$(realpath "$1")/build/images
out=$2
loader=/home/orcinus/gkd350h-work/stock/loader.bin
[ ! -e "$out" ] || { echo "$out is there already" >&2; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
M=2048  # Sectors in a MiB.
boot=32768; bootSize=$((256*M)); root=$((boot+bootSize)); rootSize=$((512*M)); settings=$((root+rootSize)); settingsSize=$((512*M))
[ "$(stat -c %s "$images/rootfs.squashfs")" -le $((rootSize*512)) ]

truncate -s $(((settings+settingsSize+M)*512)) "$work/image"
sfdisk -q "$work/image" <<END
label: gpt
label-id: 4D58354B-0000-4000-8000-000000000000
first-lba: 34
start=$boot, size=$bootSize, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name="boot", uuid=4D58354B-0000-4000-8000-000000000001, attrs="LegacyBIOSBootable"
start=$root, size=$rootSize, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4, name="system", uuid=4D58354B-0000-4000-8000-000000000002
start=$settings, size=$settingsSize, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4, name="settings", uuid=4D58354B-0000-4000-8000-000000000003
END
dd if="$loader" of="$work/image" bs=512 skip=64 seek=64 count=$((32768-64)) conv=notrunc status=none

truncate -s $((bootSize*512)) "$work/boot"
mformat -i "$work/boot" -F -v MX5KBOOT ::
mmd -i "$work/boot" ::/extlinux
mcopy -i "$work/boot" "$images/Image" ::/KERNEL
mcopy -i "$work/boot" "$images"/rk3576-gamekiddy-gkd350h-ultra.dtb ::/
mcopy -i "$work/boot" "$here/board/extlinux.conf" ::/extlinux/extlinux.conf
truncate -s $((settingsSize*512)) "$work/settings"
mke2fs -q -t ext4 -L MX5KSET -m 1 -E lazy_itable_init=0 "$work/settings"
dd if="$work/boot" of="$work/image" bs=1M seek=$((boot/M)) conv=notrunc,sparse status=none
dd if="$images/rootfs.squashfs" of="$work/image" bs=1M seek=$((root/M)) conv=notrunc,sparse status=none
dd if="$work/settings" of="$work/image" bs=1M seek=$((settings/M)) conv=notrunc,sparse status=none

# What the loader and the parts are now, once more from the image itself.
cmp <(dd if="$work/image" bs=512 skip=64 count=$((32768-64)) status=none) <(dd if="$loader" bs=512 skip=64 count=$((32768-64)) status=none)
cmp -n "$(stat -c %s "$images/rootfs.squashfs")" -i $((root*512)):0 "$work/image" "$images/rootfs.squashfs"
mdir -i "$work/image@@$((boot*512))" ::/ ::/extlinux
sfdisk -l "$work/image"
mv "$work/image" "$out"
sha256sum "$out"
