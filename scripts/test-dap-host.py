#!/usr/bin/env python3
"""Exercise the host-only Buildroot tar with a private PipeWire sink and MPD."""
import argparse
import math
import os
from pathlib import Path
import socket
import struct
import subprocess
import tarfile
import time
import uuid
import wave


def until(check, timeout=25):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = check()
        if value:
            return value
        time.sleep(0.1)
    raise RuntimeError("No expected result before timeout")


def protocol(endpoint, command):
    with socket.socket(socket.AF_UNIX) as stream:
        stream.settimeout(3)
        stream.connect(str(endpoint))
        with stream.makefile("rb") as lines:
            if not lines.readline().startswith(b"OK MPD "):
                raise RuntimeError("Missing MPD greeting")
            stream.sendall((command + "\n").encode())
            result = []
            for line in lines:
                line = line.decode().rstrip("\n")
                if line == "OK":
                    return result
                if line.startswith("ACK"):
                    raise RuntimeError(line)
                result.append(line)
    raise RuntimeError("MPD disconnected")


def prepare(work, rootfs):
    for path in ("run", "music", "playlists", "exercise"):
        (work / path).mkdir(mode=0o700)
    uid = os.getuid()
    gid = os.getgid()
    with tarfile.open(rootfs) as archive:
        passwd = archive.extractfile("./etc/passwd").read().decode()
    if not any(line.split(":")[2] == str(uid) for line in passwd.splitlines()):
        passwd = passwd.rstrip("\n") + f"\ngkd-test:x:{uid}:{gid}:GKD smoke test:/gkd-test:/bin/sh\n"
    (work / "passwd").write_text(passwd)
    (work / "machine-id").write_text(uuid.uuid4().hex + "\n")
    tone = [int(3000 * math.sin(2 * math.pi * 440 * i / 48000)) for i in range(48000)]
    with wave.open(str(work / "music/test.wav"), "wb") as audio:
        audio.setparams((1, 2, 48000, 0, "NONE", "not compressed"))
        audio.writeframes(struct.pack("<48000h", *tone) * 20)
    (work / "mpd.conf").write_text(
        'music_directory "/gkd-test/music"\n'
        'playlist_directory "/gkd-test/playlists"\n'
        'db_file "/gkd-test/db"\n'
        'bind_to_address "/gkd-test/run/mpd"\n'
        'auto_update "no"\n'
        'audio_output {\n'
        '  type "pulse"\n'
        '  name "GKD host only"\n'
        '  sink "gkd_test_null"\n'
        '  mixer_type "none"\n'
        '}\n'
    )


def run(args):
    args.work.mkdir(mode=0o700)
    prepare(args.work, args.rootfs)
    image = subprocess.check_output(["docker", "import", str(args.rootfs)], text=True).strip()
    name = "gkd-dap-smoke-" + uuid.uuid4().hex[:10]
    server = None
    try:
        script = Path(__file__).with_name("run-dap-host-smoke.sh").resolve()
        cmd = [
            "docker", "run", "--rm", "--name", name,
            "--network", "none", "--cap-drop", "ALL",
            "--security-opt", "no-new-privileges", "--read-only",
            "--tmpfs", "/tmp:rw,nosuid,nodev",
            "--user", f"{os.getuid()}:{os.getgid()}",
            "--mount", f"type=bind,src={args.work},dst=/gkd-test",
            "--mount", f"type=bind,src={args.font},dst=/font,readonly",
            "--mount", f"type=bind,src={args.work / 'passwd'},dst=/etc/passwd,readonly",
            "--mount", f"type=bind,src={args.work / 'machine-id'},dst=/etc/machine-id,readonly",
            "--mount", f"type=bind,src={script},dst=/smoke.sh,readonly",
            "--entrypoint", "/bin/sh", image, "/smoke.sh",
        ]
        with (args.work / "container.log").open("wb") as log:
            server = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT)

            def ready():
                if server.poll() is not None:
                    raise RuntimeError("Container exited before readiness")
                return (args.work / "ready").exists()

            until(ready, 45)
            endpoint = args.work / "run/mpd"
            talk = lambda command: protocol(endpoint, command)
            if "state: stop" not in talk("status"):
                raise RuntimeError("MPD startup was not stopped")
            talk("update")
            until(lambda: "file: test.wav" in talk("listall"))
            talk('add "test.wav"')
            talk("play")
            until(lambda: "state: play" in talk("status"))
            sink_id = next(
                line.split()[0] for line in (args.work / "sinks.log").read_text().splitlines()
                if line.split()[1] == "gkd_test_null"
            )

            def inputs_at_sink():
                inputs = subprocess.check_output([
                    "docker", "exec", "-e", "PULSE_SERVER=unix:/gkd-test/run/pulse/native",
                    name, "pactl", "list", "short", "sink-inputs",
                ], text=True)
                return inputs if any(line.split()[1] == sink_id for line in inputs.splitlines()) else ""

            inputs = until(inputs_at_sink)
            (args.work / "sink-inputs.log").write_text(inputs)
            ui_log = args.work / "ui.log"
            until(lambda: "playing=1" in ui_log.read_text())
            until(lambda: "rate=48000 Hz" in ui_log.read_text())
            if not (args.work / "history").is_file():
                raise RuntimeError("UI did not save its private library history")
            talk("stop")
            until(lambda: "state: stop" in talk("status"))
            (args.work / "mpd-end.log").write_text("\n".join(talk("status")) + "\n")
            (args.work / "done").touch()
            if server.wait(timeout=15) != 0:
                raise RuntimeError("Smoke container failed to exit cleanly")
        print("DAP_HOST_SMOKE_PASS")
    finally:
        if server is not None and server.poll() is None:
            subprocess.run(["docker", "stop", "--time", "2", name], check=False, capture_output=True)
            server.wait(timeout=10)
        subprocess.run(["docker", "image", "rm", image], check=False, capture_output=True)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("rootfs", type=lambda path: Path(path).resolve(strict=True))
parser.add_argument("font", type=lambda path: Path(path).resolve(strict=True))
parser.add_argument("work", type=lambda path: Path(path).resolve())
run(parser.parse_args())
