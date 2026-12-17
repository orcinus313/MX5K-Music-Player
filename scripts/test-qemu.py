#!/usr/bin/env python3
"""Boot the candidate Linux and rootfs with a host-only QEMU virt board."""

import argparse
import os
from pathlib import Path
import selectors
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path)
    args = parser.parse_args()
    command = [
        "qemu-system-aarch64", "-machine", "virt,gic-version=3",
        "-cpu", "cortex-a57", "-m", "256M", "-nographic",
        "-nic", "none", "-no-reboot", "-kernel", str(args.images / "Image"),
        "-drive", f"if=none,format=raw,readonly=on,id=root,file={args.images / 'rootfs.squashfs'}",
        "-device", "virtio-blk-device,drive=root",
        "-append", "console=ttyAMA0 root=/dev/vda rootfstype=squashfs ro rootwait",
    ]
    with subprocess.Popen(
        command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    ) as guest, selectors.DefaultSelector() as polls:
        polls.register(guest.stdout, selectors.EVENT_READ)
        seen = b""
        deadline = time.monotonic() + 80
        try:
            while time.monotonic() < deadline:
                if not polls.select(timeout=1):
                    continue
                block = os.read(guest.stdout.fileno(), 16384)
                if not block:
                    break
                print(block.decode(errors="replace"), end="", flush=True)
                seen += block
                if b"GKD_PHASE4A_READY" in seen and any(
                    b" squashfs ro" in line for line in seen.splitlines() if line.startswith(b"GKD_PHASE4A_ROOT ")
                ):
                    print("GKD_PHASE4A_QEMU_READ_ONLY_ROOT_PASS")
                    return
                if b"Kernel panic" in seen:
                    break
            raise SystemExit("Guest did not reach the read-only rootfs marker")
        finally:
            guest.terminate()
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                guest.kill()
                guest.wait()


if __name__ == "__main__":
    main()
