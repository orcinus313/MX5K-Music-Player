#!/usr/bin/env python3
"""Boot Phase 4C in an isolated QEMU virt machine, without a board or SD."""
import argparse
import os
from pathlib import Path
import selectors
import subprocess
import tempfile
import time
import struct
import wave


def test(images, tools, guest):
    cmd = ["qemu-system-aarch64", "-machine", "virt,gic-version=3",
           "-cpu", "cortex-a57", "-smp", "2", "-m", "512M", "-nographic",
           "-nic", "none", "-no-reboot", "-kernel", str(images / "Image"),
           "-drive", f'if=none,format=raw,readonly=on,id=root,file={images / "rootfs.squashfs"}',
           "-device", "virtio-blk-device,drive=root",
           "-append", "console=ttyAMA0 root=/dev/vda rootfstype=squashfs ro rootwait" +
                      (" gkd.dap=guest gkd.test=reconnect" if guest else "")]
    marker = (b"GKD_PHASE4C_SERVICES_READY dummy sink=gkd_safe_null volume=0% mute=yes"
              if guest else b"GKD_PHASE4C_HARDWARE_GATED")
    with tempfile.TemporaryDirectory(dir=tools) as directory:
        if guest:
            data = Path(directory) / "guest.ext4"
            with data.open("xb") as f:
                f.truncate(32 * 1024 * 1024)
            seed = Path(directory) / "seed"
            (seed / "dap/music").mkdir(parents=True)
            with wave.open(str(seed / "dap/music/virtual-tone.wav"), "wb") as wav:
                wav.setparams((1, 2, 48000, 0, "NONE", "not compressed"))
                wav.writeframes(struct.pack("<48h", *([2000] * 24 + [-2000] * 24)) * 12000)
            subprocess.run(["mke2fs", "-q", "-F", "-t", "ext4", "-L", "GKD4C-QEMU",
                            "-U", "6156ea51-384c-5572-9896-0953b94c75b4", "-d", seed, data], check=True)
            for field in ("uid", "gid"):
                subprocess.run(["debugfs", "-w", "-R", f"set_inode_field /dap {field} 1200", data],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
            # QEMU virt probes MMIO transports in reverse allocation order.
            root_device = cmd.index("virtio-blk-device,drive=root") - 1
            cmd[root_device:root_device] = ["-drive", f"if=none,format=raw,id=data,file={data}",
                                            "-device", "virtio-blk-device,drive=data"]
        with subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT) as vm, selectors.DefaultSelector() as wait:
            wait.register(vm.stdout, selectors.EVENT_READ)
            seen = bytearray()
            deadline = time.monotonic() + 95
            try:
                while time.monotonic() < deadline:
                    if not wait.select(timeout=1):
                        continue
                    chunk = os.read(vm.stdout.fileno(), 4096)
                    if not chunk:
                        break
                    print(chunk.decode(errors="replace"), end="", flush=True)
                    seen.extend(chunk)
                    ready = marker in seen
                    if guest:
                        ready = (ready and b"GKD_PHASE4C_INJECT_PIPEWIRE_EXIT" in seen
                                 and b"GKD_PHASE4C_RECONNECT_SAFE_READY" in seen
                                 and b"GKD_PHASE4C_QEMU_PULSE_ROUTE_PASS" in seen)
                    root = any(b" squashfs ro" in line for line in seen.splitlines()
                               if line.startswith(b"GKD_PHASE4C_ROOT "))
                    if ready and root:
                        print(f"GKD_PHASE4C_SYSTEM_PASS guest={guest}")
                        return
                    if b"Kernel panic" in seen or b"SERVICES_GATED_AFTER_FAILURE" in seen:
                        break
                raise RuntimeError(f"Missing QEMU boot result, guest={guest}")
            finally:
                vm.terminate()
                try:
                    vm.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    vm.kill()
                    vm.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", type=Path)
    parser.add_argument("scratch", type=Path)
    parser.add_argument("--guest", action="store_true")
    args = parser.parse_args()
    test(args.images, args.scratch, args.guest)
