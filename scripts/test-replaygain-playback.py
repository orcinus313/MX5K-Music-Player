#!/usr/bin/env python3
"""Exercise the ReplayGain MPD client and measure its software limiter."""
import argparse
import array
import importlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

from mutagen.flac import FLAC

support = importlib.import_module("dap-host-protocol")


def run(args):
    work = args.work
    work.mkdir(mode=0o700)
    music = work / "music"
    music.mkdir()
    target = music / "limiter.flac"
    shutil.copy2(args.fixture, target)
    tags = FLAC(target)
    tags["REPLAYGAIN_TRACK_GAIN"] = "+20.00 dB"
    tags["REPLAYGAIN_TRACK_PEAK"] = "0.750000"
    tags["REPLAYGAIN_ALBUM_GAIN"] = "-9.00 dB"
    tags["REPLAYGAIN_ALBUM_PEAK"] = "0.750000"
    tags.save()
    socket = work / "mpd"
    fifo = work / "fifo"
    os.mkfifo(fifo, 0o600)
    config = work / "mpd.conf"
    config.write_text(
        f'music_directory "{music}"\ndb_file "{work / "db"}"\n'
        f'bind_to_address "{socket}"\nreplaygain_limit "yes"\n'
        f'audio_output {{\n type "fifo"\n name "PCM only"\n path "{fifo}"\n'
        ' format "44100:16:2"\n mixer_type "none"\n replay_gain_handler "software"\n}\n'
    )
    prefix = work / "qemu-prefix"
    (prefix / "proc/self").mkdir(parents=True)
    (prefix / "proc/self/status").write_text("Name:\tmpd\nThreads:\t1\n")
    for entry in args.root.iterdir():
        if entry.name != "proc":
            (prefix / entry.name).symlink_to(entry)
    qemu = [str(args.qemu), "-L", str(prefix)]

    def talk(command):
        return support.protocol(socket, command)

    def sock_ready():
        try:
            return bool(talk("status"))
        except (OSError, RuntimeError):
            return False

    def peak(mode):
        talk(f"replay_gain_mode {mode}")
        if talk("replay_gain_status") != [f"replay_gain_mode: {mode}"]:
            raise RuntimeError("ReplayGain command readback differs")
        talk("play")
        deadline = time.monotonic() + 12
        pcm = bytearray()
        while time.monotonic() < deadline:
            try:
                while chunk := os.read(reader, 65536):
                    pcm.extend(chunk)
            except BlockingIOError:
                pass
            if "state: stop" in talk("status"):
                break
            time.sleep(0.02)
        else:
            raise RuntimeError("PCM playback timed out")
        samples = array.array("h")
        samples.frombytes(pcm[:len(pcm) - len(pcm) % 2])
        result = max(map(abs, samples))
        print(f"{mode}: peak={result}, frames={len(samples)//2}", flush=True)
        return result

    with (work / "mpd.log").open("wb") as log:
        with subprocess.Popen([*qemu, str(args.root / "usr/bin/mpd"), "--no-daemon",
                               "--stderr", str(config)], stderr=log, stdout=log) as mpd:
            reader = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)
            try:
                support.until(sock_ready)
                test_qemu = [str(args.qemu), "-L", str(args.ui_root)]
                subprocess.run([*test_qemu, str(args.player_test), str(socket),
                                str(work / "gain-settings")], check=True, timeout=30)
                if args.event_shim:
                    events = work / "events.txt"
                    events.write_text("1100 L\n150 Down\n150 B\n150 Down\n150 B\n")
                    settings = work / "ui-settings"
                    environment = {**os.environ, "GKD_DAP_TEST_EVENTS": str(events),
                                   "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy",
                                   "XDG_RUNTIME_DIR": str(work)}
                    command = [*test_qemu, "-E", f"LD_PRELOAD={args.event_shim}",
                               str(args.ui_root / "usr/bin/gkd-dap-ui"), "--trace", "--software",
                               "--font", str(args.root / "usr/share/fonts/gkd/NotoSansCJKjp-Regular.otf"),
                               "--socket", str(socket), "--settings", str(settings)]
                    with (work / "ui.log").open("wb") as out, subprocess.Popen(
                       command, env=environment, stdout=out, stderr=subprocess.STDOUT,
                    ) as ui:
                        try:
                            support.until(lambda: talk("replay_gain_status") == ["replay_gain_mode: album"])
                            active = settings.with_name(settings.name + ".replaygain")
                            support.until(lambda: active.exists() and active.read_text() == "album\n")
                            print("REPLAYGAIN_SDL_CONTROLLER_MENU_PASS", flush=True)
                        finally:
                            ui.terminate()
                            ui.wait(timeout=8)
                if args.copy_plan:
                    cli = Path(__file__).with_name("gkd-replaygain.py")
                    subprocess.run([sys.executable, str(cli), "write-copy", "--plan", str(args.copy_plan),
                                    "--confirm", args.confirm, "--output", str(music / "imported"),
                                    "--scanner", str(args.scanner), "--decoder", str(args.decoder),
                                    "--mpd-root", str(music), "--mpd-socket", str(socket)], check=True)
                    support.until(lambda: any(x.startswith("file: imported/") for x in talk("listall")))
                    print("REPLAYGAIN_MPD_DB_REFRESH_PASS", flush=True)
                talk("update")
                support.until(lambda: "file: limiter.flac" in talk("listall"))
                talk('add "limiter.flac"')
                talk("play")
                blocked_plan = work / "playing.json"
                scan = subprocess.run([
                    sys.executable, str(Path(__file__).with_name("gkd-replaygain.py")),
                    "analyze", "--root", str(music), "--scope", "track", "--selection", "limiter.flac",
                    "--scanner", str(args.scanner), "--mpd-socket", str(socket), "--plan", str(blocked_plan),
                ], capture_output=True, text=True, timeout=5)
                if not scan.returncode or blocked_plan.exists() or "再生中" not in scan.stderr:
                    raise RuntimeError("Scan was not blocked for currently playing track")
                talk("stop")
                try:
                    while os.read(reader, 65536):
                        pass
                except BlockingIOError:
                    pass
                print("REPLAYGAIN_PLAYING_TRACK_GUARD_PASS", flush=True)
                levels = {mode: peak(mode) for mode in ("off", "track", "album")}
                if not 0 < levels["album"] < levels["off"] < levels["track"] < 32760:
                    raise RuntimeError("Software gain or peak limiting did not match the synthetic fixture")
                if talk("status") and "state: stop" not in talk("status"):
                    raise RuntimeError("Unexpected state at end of playback")
                print("REPLAYGAIN_PCM_LIMIT_PASS")
            finally:
                os.close(reader)
                mpd.terminate()
                mpd.wait(timeout=8)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("qemu", "root", "ui_root", "player_test", "fixture", "work"):
        p.add_argument(name, type=lambda value: Path(value).resolve())
    for name in ("copy-plan", "scanner", "decoder", "event-shim"):
        p.add_argument("--" + name, type=lambda value: Path(value).resolve())
    p.add_argument("--confirm")
    run(p.parse_args())
