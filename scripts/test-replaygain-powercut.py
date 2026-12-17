#!/usr/bin/env python3
"""Cut power to a QEMU guest at named ReplayGain commit barriers."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import selectors
import shutil
import subprocess
import time

PAYLOAD = r'''
import argparse, importlib, json, os, signal, sys
from pathlib import Path
sys.path.insert(0, "/usr/libexec/gkd")
w = importlib.import_module("gkd-replaygain-worker")
root, state = Path("/data/music"), Path("/data/state")
request = state / "request.json"
mode = sys.argv[1]
args = argparse.Namespace(root=root, state=state, request=request, socket=None, album=0,
                          scanner="/usr/bin/rsgain", decoder="/usr/bin/ffmpeg")
request.write_text('["tone.flac"]')
w.read_results(args)
row = json.loads((state / "plan.json").read_text())["rows"][0]
assert row["measurement"] and not row["reason"], row
exchange, journal = w.exchange, w.write_json
def cut():
    print("GKD_POWER_CUT " + mode, flush=True)
    while True:
        signal.pause()
def hook_exchange(first, second):
    if mode == "before-exchange":
        cut()
    exchange(first, second)
    if mode == "before-directory-sync":
        cut()
def hook_journal(path, data):
    journal(path, data)
    if path.name == "pending-cut.json" and data["phase"] == "synced":
        cut()
w.exchange = hook_exchange
w.write_json = hook_journal
w.save_file(args, row, state / "pending-cut.json", lambda: None)
assert False, "Fault barrier not found"
'''


def cmd(*args, **options):
    return subprocess.run(args, check=True, **options)


def run(args):
    args.work.mkdir()
    reference = hashlib.sha256(args.fixture.read_bytes()).hexdigest()
    for phase in ("before-exchange", "before-directory-sync", "after-sync"):
        case = args.work / phase
        case.mkdir()
        seed = case / "seed"
        (seed / "music").mkdir(parents=True)
        (seed / "state").mkdir()
        shutil.copy2(args.fixture, seed / "music/tone.flac")
        (seed / "fault.py").write_text(PAYLOAD)
        disk = case / "guest.ext4"
        with disk.open("xb") as file:
            file.truncate(48 * 1024 * 1024)
        cmd("mke2fs", "-q", "-t", "ext4", "-F", "-d", seed, disk)
        command = [
            "qemu-system-aarch64", "-machine", "virt,gic-version=3", "-cpu", "cortex-a57",
            "-smp", "2", "-m", "512", "-nographic", "-nic", "none", "-no-reboot",
            "-kernel", args.images / "Image",
            "-drive", f"if=none,format=raw,id=data,cache=none,file={disk}",
            "-device", "virtio-blk-device,drive=data",
            "-drive", f'if=none,format=raw,readonly=on,id=root,file={args.images / "rootfs.squashfs"}',
            "-device", "virtio-blk-device,drive=root",
            "-append", "console=ttyAMA0 root=/dev/vda rootfstype=squashfs ro rootwait init=/bin/sh",
        ]
        with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT) as guest, selectors.DefaultSelector() as ready:
            try:
                ready.register(guest.stdout, selectors.EVENT_READ)
                deadline = time.monotonic() + 90
                command_sent = False
                transcript = bytearray()
                while time.monotonic() < deadline:
                    if not ready.select(timeout=0.5):
                        continue
                    chunk = os.read(guest.stdout.fileno(), 8192)
                    if not chunk:
                        break
                    transcript.extend(chunk)
                    if not command_sent and b"~ # " in transcript:
                        guest.stdin.write(
                            ("date -u -s '2026-01-01 00:00:00' >/dev/null && "
                             "mount -t proc proc /proc && mount -t ext4 /dev/vdb /data && "
                             f"python3 /data/fault.py {phase}\n").encode()
                        )
                        guest.stdin.flush()
                        command_sent = True
                    if f"GKD_POWER_CUT {phase}".encode() in transcript:
                        break
                    if command_sent and b"Traceback (most recent call last)" in transcript:
                        raise RuntimeError("Guest ReplayGain worker failed before the requested barrier")
                else:
                    raise RuntimeError("Guest did not reach the requested barrier")
                if f"GKD_POWER_CUT {phase}".encode() not in transcript:
                    raise RuntimeError("Guest exited before the barrier")
            finally:
                (case / "serial.log").write_bytes(transcript)
                guest.kill()
                guest.wait()
        # e2fsck replays the journal on the disposable image, then a second pass verifies it.
        replay = subprocess.run(["e2fsck", "-p", disk], capture_output=True, text=True)
        assert replay.returncode in (0, 1, 2), replay.stdout + replay.stderr
        verify = subprocess.run(["e2fsck", "-fn", disk], capture_output=True, text=True)
        (case / "recovery.log").write_text(replay.stdout + replay.stderr + verify.stdout + verify.stderr)
        verify.check_returncode()
        journal = json.loads(cmd("debugfs", "-R", "cat /state/pending-cut.json", disk,
                                 capture_output=True).stdout)
        assert journal["original"] == reference and journal["phase"] == (
            "synced" if phase == "after-sync" else "ready")
        media = cmd("debugfs", "-R", "cat /music/tone.flac", disk, capture_output=True).stdout
        sound = hashlib.sha256(media).hexdigest()
        staged = cmd("debugfs", "-R", "cat /music/.gkd-rg-pending-cut/replacement.flac", disk,
                     capture_output=True).stdout
        assert {sound, hashlib.sha256(staged).hexdigest()} == {reference, journal["replacement"]}
        if phase == "before-exchange":
            assert sound == reference
        if phase == "after-sync":
            assert sound == journal["replacement"]
        print(f"PASS {phase} ext4 replay / retained candidates / live={'original' if sound == reference else 'tagged'}",
              flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("images", "work", "fixture"):
        parser.add_argument("--" + name, type=Path, required=True)
    run(parser.parse_args())
