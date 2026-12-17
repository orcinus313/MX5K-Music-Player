#!/usr/bin/env python3
"""Assemble a GKD candidate in an exclusively created regular file."""

import argparse
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

SECTOR = 512
MIB = 1024 * 1024
LOADER_OFFSET = 64 * SECTOR
DISK_ID = 0x474B440A
EPOCH = 1795392000
BOOT_DTB = "rk3576-gkd350h-ultra.dtb"
BOOT_UUID = "79a5a4ee-3952-4143-a2cf-604cc9933ea7"
DATA_UUID = "1cac20a3-b330-450e-8f49-6b7ebc2d3f84"
PARTITIONS = ((16 * MIB, 64 * MIB), (80 * MIB, 32 * MIB), (112 * MIB, 64 * MIB))


def select_profile(profile):
    global DISK_ID, BOOT_UUID, DATA_UUID, PARTITIONS
    if profile in ("4c", "replaygain"):
        DISK_ID = 0x474B440C
        BOOT_UUID = "7cdaac28-0166-5e2d-9c30-f9e2e47f693c"
        DATA_UUID = "55b2b957-6a11-51ce-a810-ad4be3669fde"
        PARTITIONS = ((16 * MIB, 64 * MIB), (80 * MIB, 192 * MIB), (272 * MIB, 128 * MIB))
    if profile == "replaygain":
        DISK_ID = 0x474B4452
        BOOT_UUID = "84c33547-bc43-4f91-8540-8ca04c73acda"
        DATA_UUID = "7faeb7aa-e70b-4368-aa50-57f2735cc050"



def filesystem(path, length, kind, label, uuid, source=None):
    with path.open("xb") as image:
        image.truncate(length)
    environment = {**os.environ, "TZ": "UTC", "E2FSPROGS_FAKE_TIME": str(EPOCH)}
    options = f"hash_seed={uuid},lazy_itable_init=0,lazy_journal_init=0"
    command = ["mke2fs", "-q", "-F", "-t", kind, "-L", label, "-U", uuid, "-E", options]
    if source is not None:
        command.extend(["-d", str(source)])
    subprocess.run([*command, str(path)], env=environment, check=True)
    if source is not None:
        commands = path.with_suffix(".debugfs")
        entries = ["/", "/lost+found", "/Image", f"/{BOOT_DTB}", "/extlinux", "/extlinux/extlinux.conf"]
        fields = ("atime", "ctime", "mtime", "crtime")
        commands.write_text(
            "".join(f"set_inode_field {entry} {field} @{EPOCH}\n" for entry in entries for field in fields)
        )
        result = subprocess.run(
            ["debugfs", "-w", "-f", str(commands), str(path)],
            env=environment, check=True, text=True, capture_output=True,
        )
        if any(":" in line for line in result.stderr.splitlines()[1:]):
            raise ValueError(result.stderr)
    subprocess.run(["e2fsck", "-fn", str(path)], env=environment, check=True)


def partition_table():
    header = bytearray(SECTOR)
    struct.pack_into("<I", header, 440, DISK_ID)
    for index, (offset, size) in enumerate(PARTITIONS):
        struct.pack_into(
            "<B3sB3sII", header, 446 + 16 * index,
            0x80 if index == 0 else 0, b"\xfe\xff\xff", 0x83, b"\xfe\xff\xff",
            offset // SECTOR, size // SECTOR,
        )
    header[510:] = b"\x55\xaa"
    return header


def place(image, source, offset, capacity):
    if source.stat().st_size > capacity:
        raise ValueError(f"{source} exceeds its allocated region")
    image.seek(offset)
    with source.open("rb") as payload:
        shutil.copyfileobj(payload, image)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("kernel-dir", "bootloader", "extlinux", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--profile", choices=("4a", "4c", "replaygain"), default="4a")
    args = parser.parse_args()
    select_profile(args.profile)
    rootfs = args.kernel_dir / "rootfs.squashfs"
    with rootfs.open("rb") as source:
        if source.read(4) != b"hsqs":
            raise ValueError("Expected a SquashFS root filesystem")
    with args.bootloader.open("rb") as source:
        if source.read(4) not in (b"RKNS", b"RK35"):
            raise ValueError("Expected a Rockchip boot header")
    expected_root = f"root=PARTUUID={DISK_ID:08x}-02"
    if expected_root not in args.extlinux.read_text():
        raise ValueError("extlinux root PARTUUID does not match the image")
    with tempfile.TemporaryDirectory(prefix="gkd-sd-", dir=args.output.parent) as tree:
        temp = Path(tree)
        boot = temp / "boot"
        (boot / "extlinux").mkdir(parents=True)
        for name in ("Image", BOOT_DTB):
            shutil.copyfile(args.kernel_dir / name, boot / name)
        shutil.copyfile(args.extlinux, boot / "extlinux/extlinux.conf")
        boot_fs, data_fs = temp / "boot.ext2", temp / "data.ext4"
        filesystem(boot_fs, PARTITIONS[0][1], "ext2", "GKD-BOOT", BOOT_UUID, boot)
        filesystem(data_fs, PARTITIONS[2][1], "ext4", "GKD-DATA", DATA_UUID)
        if args.output.exists() or args.output.is_symlink():
            raise FileExistsError(args.output)
        candidate = temp / "sd.img"
        with candidate.open("xb") as image:
            image.truncate(sum(PARTITIONS[-1]))
            image.write(partition_table())
            place(image, args.bootloader, LOADER_OFFSET, PARTITIONS[0][0] - LOADER_OFFSET)
            for (offset, capacity), source in zip(PARTITIONS, (boot_fs, rootfs, data_fs)):
                place(image, source, offset, capacity)
        os.link(candidate, args.output)


if __name__ == "__main__":
    main()
