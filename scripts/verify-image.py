#!/usr/bin/env python3
"""Check the exact bootloader range, partition bounds and payload readback."""

import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from importlib import import_module

layout = import_module("make-sd")


def fdt(path, node, prop):
    return subprocess.check_output(["fdtget", path, node, prop], text=True).strip()


def verify_device_tree(path):
    assert fdt(path, "/aliases", "mmc0") == "/soc/mmc@2a310000"
    assert fdt(path, "/soc/mmc@2a310000", "status") == "okay"
    for node in ("mmc@2a320000", "mmc@2a330000", "spi@2a300000", "spi@2a340000"):
        assert fdt(path, f"/soc/{node}", "status") == "disabled"


def run(*command):
    subprocess.run(command, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "linux", "boot", "extlinux"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--profile", choices=("4a", "4c", "replaygain"), default="4a")
    args = parser.parse_args()
    layout.select_profile(args.profile)
    bootloader = (args.boot / "u-boot-rockchip.bin").read_bytes()
    root = (args.linux / "rootfs.squashfs").read_bytes()
    linux_dtb = args.linux / layout.BOOT_DTB
    uboot_dtb = args.boot / "u-boot.dtb"
    for path in (linux_dtb, uboot_dtb):
        verify_device_tree(path)
    assert fdt(linux_dtb, "/soc/i2c@2ac40000/pmic@23", "status") == "disabled"
    assert linux_dtb.read_bytes() != uboot_dtb.read_bytes()
    assert fdt(uboot_dtb, "/chosen", "u-boot,spl-boot-order") == "/soc/mmc@2a310000"

    with args.image.open("rb") as image, tempfile.TemporaryDirectory(prefix="gkd-verify-") as directory:
        temp = Path(directory)
        mbr = image.read(layout.SECTOR)
        assert mbr == layout.partition_table()
        last_end = layout.LOADER_OFFSET + len(bootloader)
        for index, (offset, capacity) in enumerate(layout.PARTITIONS):
            assert last_end <= offset
            start, count = struct.unpack_from("<II", mbr, 454 + 16 * index)
            assert (start * layout.SECTOR, count * layout.SECTOR) == (offset, capacity)
            last_end = offset + capacity
        assert args.image.stat().st_size == last_end
        image.seek(layout.LOADER_OFFSET)
        assert image.read(len(bootloader)) == bootloader
        assert b"\xd0\x0d\xfe\xed" == bootloader[0x800000 - layout.LOADER_OFFSET : 0x800004 - layout.LOADER_OFFSET]
        for index, filename in enumerate(("boot.ext2", "root.squashfs", "data.ext4")):
            offset, capacity = layout.PARTITIONS[index]
            image.seek(offset)
            content = image.read(capacity)
            if index == 1:
                assert content.startswith(root) and not any(content[len(root):])
            else:
                fs = temp / filename
                fs.write_bytes(content)
                run("e2fsck", "-fn", str(fs))
        for name, original in (
            ("Image", args.linux / "Image"),
            (layout.BOOT_DTB, linux_dtb),
            ("extlinux/extlinux.conf", args.extlinux),
        ):
            extracted = temp / Path(name).name
            run("debugfs", "-R", f"dump /{name} {extracted}", str(temp / "boot.ext2"))
            assert extracted.read_bytes() == original.read_bytes()

    run("sfdisk", "--verify", str(args.image))
    run("sfdisk", "--json", str(args.image))
    print(f"GKD_PHASE{args.profile.upper()}_IMAGE_READBACK_PASS")


if __name__ == "__main__":
    main()
