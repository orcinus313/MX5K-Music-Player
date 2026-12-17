#!/usr/bin/env python3
"""Decode synthetic tracks and exercise UI/MPD IPC with AArch64 user mode."""
import argparse
import array
import os
from pathlib import Path
import shutil
import subprocess
import time

from importlib import import_module

protocol = import_module("dap-host-protocol").protocol
until = import_module("dap-host-protocol").until


def spawn(command, log, environment):
    with log.open("ab") as out:
        return subprocess.Popen(command, stdout=out, stderr=subprocess.STDOUT, env=environment)


def stop(process, abrupt=False):
    if process is not None and process.poll() is None:
        process.kill() if abrupt else process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def run(args):
    root, work = args.root, args.work
    work.mkdir(mode=0o700)
    for directory in ("music", "playlists", "exercise"):
        (work / directory).mkdir()
    tracks = tuple(f"tone.{ext}" for ext in ("wav", "flac", "mp3", "ogg", "m4a", "aac"))
    for track in tracks:
        shutil.copyfile(args.fixtures / track, work / "music" / track)
    for year in ("2020", "2026"):
        if args.albums:
            shutil.copytree(args.albums / year, work / "music" / year)
    endpoint = work / "mpd.sock"
    fifo = work / "pcm.fifo"
    os.mkfifo(fifo, mode=0o600)
    configuration = work / "mpd.conf"
    configuration.write_text(
        f'music_directory "{work / "music"}"\n'
        f'playlist_directory "{work / "playlists"}"\n'
        f'db_file "{work / "db"}"\n'
        f'state_file "{work / "state"}"\n'
        f'bind_to_address "{endpoint}"\n'
        'restore_paused "yes"\n'
        'auto_update "no"\n'
        'audio_output {\n'
        '  type "fifo"\n'
        '  name "Phase 4C PCM inspection"\n'
        f'  path "{fifo}"\n'
        '  format "44100:16:2"\n'
        '  mixer_type "none"\n'
        '}\n'
    )
    prefix = work / "qemu-prefix"
    (prefix / "proc/self").mkdir(parents=True)
    # MPD checks for pre-main worker threads. QEMU user mode has its own
    # threads; present a private guest-view status only to this host test.
    (prefix / "proc/self/status").write_text("Name:\tmpd\nThreads:\t1\n")
    for entry in root.iterdir():
        if entry.name != "proc":
            (prefix / entry.name).symlink_to(entry)
    base = [str(args.qemu), "-L", str(prefix)]
    mpd = [*base, str(root / "usr/bin/mpd"), "--no-daemon", "--stderr", str(configuration)]
    font = root / "usr/share/fonts/gkd/NotoSansCJKjp-Regular.otf"
    ui = [*base, str(root / "usr/bin/gkd-dap-ui"), "--software", "--trace", "--font", str(font)]
    env = {**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy",
           "XDG_RUNTIME_DIR": str(work), "HOME": str(work)}
    ui_log = work / "ui.log"
    (work / "settings").write_text("layout=top\n")
    asset_flags = []
    if args.art:
        broken = work / "corrupt.png"
        broken.write_bytes(b"not a PNG")
        for path in (args.art / "cover-large.jpg", args.art / "cover-portrait.png", broken):
            asset_flags += ["--art", str(path)]
    app = daemon = None
    def talk(command):
        return protocol(endpoint, command)

    def status(key):
        return next((line.split(": ", 1)[1] for line in talk("status")
                     if line.startswith(key + ": ")), "")

    def connected():
        try:
            return bool(talk("status"))
        except (OSError, RuntimeError):
            return False

    descriptor = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)

    def decode(track):
        talk("clear")
        talk(f'add "{track}"')
        # Discard buffered samples from the preceding track.
        try:
            while os.read(descriptor, 65536):
                pass
        except BlockingIOError:
            pass
        talk("play")
        deadline = time.monotonic() + 12
        data = bytearray()
        while time.monotonic() < deadline:
            try:
                while chunk := os.read(descriptor, 65536):
                    data.extend(chunk)
            except BlockingIOError:
                pass
            if status("state") == "stop":
                break
            time.sleep(0.02)
        talk("stop")
        if len(data) % 2:
            raise RuntimeError(f"{track}: incomplete 16-bit sample")
        samples = array.array("h")
        samples.frombytes(data)
        peak = max((abs(value) for value in samples), default=0)
        if len(data) < 44100 * 4 // 2 or not peak:
            raise RuntimeError(f"{track}: insufficient decoded PCM ({len(data)} bytes, peak={peak})")
        print(f"PCM {track} frames={len(data)//4} peak={peak}", flush=True)

    try:
        with (work / "exercise.log").open("wb") as out:
            subprocess.run([*ui, "--exercise", str(work / "exercise"), *asset_flags],
                           env=env, stdout=out, stderr=subprocess.STDOUT, check=True, timeout=45)
        if "UI_EXERCISE_PASS" not in (work / "exercise.log").read_text():
            raise RuntimeError("Missing Japanese UI exercise result")

        daemon = spawn(mpd, work / "mpd.log", env)
        until(connected)
        if status("state") != "stop":
            raise RuntimeError("MPD autoplayed at startup")
        talk("update")
        until(lambda: not status("updating_db"))
        if args.albums:
            catalog = talk("listall")
            if not all(f"file: {year}/アーティスト A/ベストアルバム/一.flac" in catalog
                       for year in ("2020", "2026")):
                raise RuntimeError("Same-named albums in distinct folders did not both enter MPD")
        app = spawn([*ui, "--socket", str(endpoint), "--history", str(work / "history"),
                     "--settings", str(work / "settings"), "--favorites", str(work / "favorites"),
                     "--playlist-dir", str(work / "playlists"), "--music-root", str(work / "music")],
                     ui_log, env)
        until(lambda: ui_log.exists() and "MPD connected=1" in ui_log.read_text())
        if "LAYOUT=top" not in ui_log.read_text():
            raise RuntimeError("Prior UI layout was not read")
        for track in tracks:
            decode(track)

        talk("clear")
        talk('add "tone.wav"')
        talk('add "tone.flac"')
        talk('save "夜の試験"')
        before_queue = [line for line in talk("playlistinfo") if line.startswith("file: ")]
        talk("play 0")
        talk("seek 0 1.0")
        talk("pause 1")
        before_elapsed = float(status("elapsed"))
        if status("state") != "pause":
            raise RuntimeError("Could not pause")
        last_online = ui_log.read_text().rfind("MPD connected=1")
        stop(daemon)
        until(lambda: ui_log.read_text().rfind("MPD connected=0") > last_online)
        daemon = spawn(mpd, work / "mpd.log", env)
        until(connected)
        if status("state") != "pause" or abs(float(status("elapsed")) - before_elapsed) > 0.3:
            raise RuntimeError("Restored state was not paused at the saved position")
        after_queue = [line for line in talk("playlistinfo") if line.startswith("file: ")]
        if after_queue != before_queue or "playlist: 夜の試験" not in talk("listplaylists"):
            raise RuntimeError("Restored queue or Japanese playlist differs")
        disconnected = ui_log.read_text().rfind("MPD connected=0")
        until(lambda: ui_log.read_text().rfind("MPD connected=1") > disconnected)

        stop(daemon, abrupt=True)
        last_online = ui_log.read_text().rfind("MPD connected=1")
        until(lambda: ui_log.read_text().rfind("MPD connected=0") > last_online)
        last_offline = ui_log.read_text().rfind("MPD connected=0")
        daemon = spawn(mpd, work / "mpd.log", env)
        until(connected)
        until(lambda: ui_log.read_text().rfind("MPD connected=1") > last_offline)
        if status("state") == "play":
            raise RuntimeError("MPD autoplayed following an abnormal exit")
        talk("stop")
        print(f"RESTORE elapsed={before_elapsed:.3f} queue=2 playlist=夜の試験", flush=True)
        for proc, label in ((daemon, "mpd"), (app, "ui")):
            memory = Path(f"/proc/{proc.pid}/status").read_text()
            print(f"HOST_QEMU_RSS {label} " + next(line for line in memory.splitlines()
                                                    if line.startswith("VmRSS:")))
        print("GKD_PHASE4C_USERMODE_PASS")
    finally:
        stop(app)
        stop(daemon)
        os.close(descriptor)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for path in ("qemu", "root", "fixtures", "work"):
        parser.add_argument(path, type=lambda value: Path(value).resolve())
    parser.add_argument("--albums", type=lambda value: Path(value).resolve())
    parser.add_argument("--art", type=lambda value: Path(value).resolve())
    run(parser.parse_args())
