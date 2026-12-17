#!/usr/bin/env python3
"""Verify maintenance exclusion and durable writes on isolated media copies."""
import argparse
import importlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import time

worker = importlib.import_module("gkd-replaygain-worker")
core = worker.core
sources = Path(__file__).resolve().parent


def until(condition, seconds=12):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            if condition():
                return
        except (OSError, RuntimeError):
            pass
        time.sleep(0.04)
    raise RuntimeError("Timed out waiting for the isolated MPD")


def run(args):
    work = args.work
    work.mkdir(mode=0o700)
    music = work / "music"
    music.mkdir()
    state = work / "state"
    state.mkdir(mode=0o700)
    request = state / "job" / "request.json"
    request.parent.mkdir()
    uri = "日本語 試験.flac"
    audio = music / uri
    shutil.copy2(args.fixture, audio)
    original = core.sha(audio)
    request.write_text(json.dumps([uri], ensure_ascii=False))
    mpd_socket, control = work / "mpd", work / "control"
    conf = work / "mpd.conf"
    state_file = work / "mpd.state"
    conf.write_text(
        f'music_directory "{music}"\nbind_to_address "{mpd_socket}"\ndb_file "{work / "db"}"\n'
        f'state_file "{state_file}"\nrestore_paused "yes"\naudio_output {{\n type "null"\n name "Silent"\n}}\n')
    prefix = work / "prefix"
    (prefix / "proc/self").mkdir(parents=True)
    (prefix / "proc/self/status").write_text("Name:\tmpd\nThreads:\t1\n")
    for item in args.mpd_root.iterdir():
        if item.name != "proc":
            (prefix / item.name).symlink_to(item)
    mpd = [args.qemu, "-L", prefix, args.mpd_root / "usr/bin/mpd", "--no-daemon", "--stderr", conf]
    env = dict(os.environ, GKD_MPD_MAINTENANCE=str(control))
    gate = work / "gate.py"
    # Inject a second client operation immediately before the graceful shutdown.
    gate.write_text(
        'import argparse, importlib, os, pathlib\n'
        'g = importlib.import_module("gkd-mpd-maintenance")\n'
        'stop = g.stop\n'
        'def inject(process):\n'
        '    path = pathlib.Path(os.environ["INJECT"])\n'
        '    if path.exists():\n'
        '        path.unlink()\n'
        '        g.core.mpd_request(os.environ["MPD_FIXTURE_SOCKET"], "add " + chr(34) + '
        'os.environ["MPD_FIXTURE_URI"] + chr(34))\n'
        '    stop(process)\n'
        'g.stop = inject\n'
        'p = argparse.ArgumentParser()\n'
        'for name in ("state", "state-file", "mpd-socket", "control"):\n'
        '    p.add_argument("--" + name, type=pathlib.Path)\n'
        'p.add_argument("command", nargs=argparse.REMAINDER)\n'
        'a = p.parse_args(); a.command = a.command[1:]\n'
        'try:\n    g.supervise(a)\nexcept KeyboardInterrupt:\n    pass\n')
    decoder = work / "decode"
    decoder.write_text("#!/bin/sh\n" +
                       'if [ -f "$SLOW_PCM" ]; then touch "$SLOW_MARKER"; sleep 2; fi\nexec ' +
                       shlex.quote(str(args.decoder)) + ' "$@"\n')
    decoder.chmod(0o700)
    slow, marker, inject = (work / name for name in ("slow", "pcm-running", "inject"))
    env.update(PYTHONPATH=os.pathsep.join([str(sources), os.environ.get("PYTHONPATH", "")]),
               INJECT=str(inject), MPD_FIXTURE_SOCKET=str(mpd_socket), MPD_FIXTURE_URI=uri,
               SLOW_PCM=str(slow), SLOW_MARKER=str(marker))
    argv = ["--root", music, "--state", state, "--request", request,
            "--socket", mpd_socket, "--scanner", args.scanner, "--decoder", decoder]

    def talk(command):
        return core.mpd_request(mpd_socket, command)

    def call(verb, expected, environment=env):
        task = subprocess.run([sys.executable, worker.__file__, verb, *argv], env=environment,
                              capture_output=True, text=True, timeout=90)
        assert expected in task.stdout, task.stdout + task.stderr
        print(task.stdout, end="", flush=True)
        return task

    with (work / "mpd.log").open("wb") as log, subprocess.Popen([
        sys.executable, gate, "--state", state, "--state-file", state_file,
        "--mpd-socket", mpd_socket, "--control", control, "--", *mpd,
    ], env=env, stdout=log, stderr=log) as supervisor:
        try:
            until(lambda: "state: stop" in talk("status"))
            talk("update")
            until(lambda: "file: " + uri in talk("listall"))
            call("scan", "D\t1")
            assert core.sha(audio) == original
            talk(f'add "{uri}"')
            call("save", "X\t再生キュー")
            talk("play")
            call("save", "X\t再生キュー")
            talk("stop")
            talk("clear")
            inject.touch()
            call("save", "停止直前に")
            until(lambda: "playlistlength: 1" in talk("status"))
            assert "state: stop" in talk("status")
            talk("clear")
            call("save", "停止を保証できない", {k: v for k, v in env.items() if k != "GKD_MPD_MAINTENANCE"})
            assert core.sha(audio) == original
            print("PASS second client play / queue-after-preview / shutdown race / unmanaged MPD", flush=True)
            with audio.open("rb+"):
                call("save", "S\t0\t1\t0")
            until(lambda: "state: stop" in talk("status"))
            assert core.sha(audio) == original
            print("PASS existing foreign file descriptor refused by write lease", flush=True)
            slow.touch()
            with subprocess.Popen([sys.executable, worker.__file__, "save", *argv], env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as job:
                until(marker.exists)
                try:
                    talk(f'add "{uri}"')
                    raise AssertionError("MPD accepted commands during tag publication")
                except OSError:
                    pass
                output = job.communicate(timeout=40)[0]
                assert job.returncode == 0 and "S\t1\t0\t0" in output, output
                print(output, end="", flush=True)
            until(lambda: "state: stop" in talk("status"))
            assert "playlistlength: 0" in talk("status")
            assert core.sha(audio) != original and not list(state.glob("pending-*.json"))
            print("PASS tag sync / MPD unavailable during save and reconnected stopped / partial rescan accepted")
        finally:
            supervisor.terminate()
            supervisor.wait(timeout=15)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for name in ("work", "fixture", "qemu", "mpd-root", "scanner", "decoder"):
        cli.add_argument("--" + name, type=Path, required=True)
    run(cli.parse_args())
