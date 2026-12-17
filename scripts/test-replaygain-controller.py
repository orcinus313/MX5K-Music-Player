#!/usr/bin/env python3
"""Exercise the AArch64 ReplayGain overlay with synthetic SDL controller events."""
import argparse
import importlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import time

protocol = importlib.import_module("dap-host-protocol")


def run(a):
    work = a.work
    work.mkdir(mode=0o700)
    music = work / "music"
    music.mkdir()
    state = work / "state"
    state_file = work / "mpd.state"
    control = work / "control"
    folder = music / "日本語 フォルダ"
    folder.mkdir()
    copied = folder / "試験音.flac"
    shutil.copy2(a.fixture, copied)
    (work / "config").write_text(
        f'music_directory "{music}"\ndb_file "{work / "db"}"\n'
        f'state_file "{state_file}"\nrestore_paused "yes"\n'
        f'bind_to_address "{work / "mpd"}"\naudio_output {{\n type "null"\n name "Test"\n}}\n')
    prefix = work / "prefix"
    (prefix / "proc/self").mkdir(parents=True)
    (prefix / "proc/self/status").write_text("Name:\tmpd\nThreads:\t1\n")
    for entry in a.mpd_root.iterdir():
        if entry.name != "proc":
            (prefix / entry.name).symlink_to(entry)

    def wrapper(name, *command):
        path = work / name
        path.write_text("#!/bin/sh\nexec " + shlex.join(map(str, command)) + ' "$@"\n')
        path.chmod(0o700)
        return path

    decoder = wrapper("decode", a.qemu, "-L", a.decoder_root, a.decoder_root / "usr/bin/ffmpeg")
    host_worker = a.worker_root / "usr/libexec/gkd/gkd-replaygain-worker.py"
    worker = work / "worker"
    worker.write_text("#!/bin/sh\nexec " + shlex.join(map(str, (
        a.qemu, "-L", a.worker_root, a.worker_root / "usr/bin/python3", host_worker))) +
        ' "$@" ' + shlex.join(map(str, ("--scanner", a.scanner, "--decoder", decoder))) + "\n")
    worker.chmod(0o700)
    events = work / "events"
    category = {"track": 1, "album": 2, "folder": 6}[a.scope]
    menu = "150 Down\n" * 5 if a.scope == "track" else ""
    events.write_text("9000 R\n" + "150 Down\n" * category + "150 B\n150 Y\n" + menu +
                      "150 B\n500 B\n5500 Down\n150 Up\n150 B\n150 Down\n150 B\n")
    env = {**os.environ, "GKD_DAP_TEST_EVENTS": str(events), "SDL_VIDEODRIVER": "dummy",
           "SDL_AUDIODRIVER": "dummy", "GKD_MPD_MAINTENANCE": str(control), "XDG_RUNTIME_DIR": str(work)}
    with (work / "mpd.log").open("wb") as out, subprocess.Popen(
        [sys.executable, Path(__file__).with_name("gkd-mpd-maintenance.py"),
         "--state", state, "--state-file", state_file, "--mpd-socket", work / "mpd", "--control", control,
         "--", a.qemu, "-L", prefix, a.mpd_root / "usr/bin/mpd", "--no-daemon", "--stderr", work / "config"],
        stdout=out, stderr=out,
    ) as mpd:
        try:
            protocol.until(lambda: (work / "mpd").is_socket())
            protocol.protocol(work / "mpd", "update")
            protocol.until(lambda: "file: 日本語 フォルダ/試験音.flac" in protocol.protocol(work / "mpd", "listall"))
            output = work / "ui.log"
            with output.open("wb") as log, subprocess.Popen([
                a.qemu, "-L", a.ui_root, "-E", f"LD_PRELOAD={a.event_shim}", a.ui_root / "usr/bin/gkd-dap-ui",
                "--trace", "--software", "--font", a.font, "--socket", work / "mpd", "--music-root", music,
                "--history", work / "history", "--replaygain-worker", worker, "--replaygain-state", state,
            ], env=env, stdout=log, stderr=log) as ui:
                try:
                    deadline = time.monotonic() + 32
                    while ui.poll() is None and time.monotonic() < deadline:
                        text = output.read_text(errors="replace")
                        if "REPLAYGAIN S\t1\t0\t0" in text:
                            print(f"PASS QEMU AArch64 UI controller: {a.scope} -> analysis -> preview -> save")
                            return
                        time.sleep(0.08)
                    raise RuntimeError(output.read_text(errors="replace"))
                finally:
                    ui.terminate()
                    ui.wait(timeout=10)
        finally:
            mpd.terminate()
            mpd.wait(timeout=10)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("work", "fixture", "qemu", "mpd-root", "ui-root", "worker-root", "decoder-root",
                 "event-shim", "font", "scanner"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--scope", choices=("track", "album", "folder"), default="track")
    run(p.parse_args())
