#!/usr/bin/env python3
"""Supervise the dedicated MPD and grant an offline tag-write interval."""
import argparse
import ctypes
import errno
import fcntl
import importlib
import os
from pathlib import Path
import signal
import socket
import stat
import subprocess

core = importlib.import_module("gkd-replaygain")


def listen(path):
    server = socket.socket(socket.AF_UNIX)
    try:
        server.bind(str(path))
        server.listen(1)
        server.settimeout(0.25)
        return server
    except BaseException:
        server.close()
        raise


def queue_is_empty(state_file):
    lines = state_file.read_text().splitlines()
    return (lines.count("state: stop") == 1 and lines.count("playlist_begin") == 1
            and lines.count("playlist_end") == 1
            and lines.index("playlist_end") == lines.index("playlist_begin") + 1)


def stamp(path):
    try:
        item = path.stat()
    except FileNotFoundError:
        return None
    return item.st_ino, item.st_ctime_ns, item.st_mtime_ns


def stop(process):
    if process.poll() is not None:
        raise RuntimeError("MPDが切断されました")
    process.terminate()
    if process.wait(timeout=12) != 0:
        raise RuntimeError("MPDが正常終了しませんでした")


def supervise(args):
    os.umask(0o077)
    owner = os.getpid()

    def attach_lifetime():
        if ctypes.CDLL(None).prctl(1, signal.SIGKILL, 0, 0, 0) or os.getppid() != owner:
            os._exit(125)

    def interrupted(*_):
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, interrupted)
    directory = args.state
    directory.mkdir(mode=0o700, exist_ok=True)
    info = directory.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != os.geteuid() or info.st_mode & 0o077:
        raise RuntimeError("ReplayGain専用領域の権限が不正です")
    process = None
    with (directory / "mpd-ownership.lock").open("a") as ownership:
        # Holding the singleton socket means one supervisor owns the live MPD socket.
        with listen(args.control) as server:
            try:
                while True:
                    fcntl.flock(ownership, fcntl.LOCK_SH)
                    if args.mpd_socket.exists():
                        if not stat.S_ISSOCK(args.mpd_socket.lstat().st_mode):
                            raise RuntimeError("MPDソケットの配置が不正です")
                        with socket.socket(socket.AF_UNIX) as probe:
                            probe.settimeout(1)
                            error = probe.connect_ex(str(args.mpd_socket))
                        if error != errno.ECONNREFUSED:  # ECONNREFUSED: only remove an abandoned local socket
                            raise RuntimeError("管理対象外のMPDが存在します")
                        args.mpd_socket.unlink()
                    process = subprocess.Popen(args.command, preexec_fn=attach_lifetime)
                    while process.poll() is None:
                        try:
                            client, _ = server.accept()
                        except TimeoutError:
                            continue
                        with client:
                            client.settimeout(4)
                            try:
                                with client.makefile("rb") as request_stream:
                                    request = request_stream.readline(16)
                                if request != b"save\n":
                                    raise ValueError("不明な保存要求")
                                status = core.mpd_request(args.mpd_socket, "status")
                                if "state: stop" not in status or "playlistlength: 0" not in status:
                                    raise ValueError("停止して再生キューを空にしてください")
                                before = stamp(args.state_file)
                                stop(process)
                                if stamp(args.state_file) == before or not queue_is_empty(args.state_file):
                                    raise ValueError("停止直前に再生状態またはキューが変わりました")
                                fcntl.flock(ownership, fcntl.LOCK_UN)
                                client.sendall(b"OK\n")
                                client.settimeout(None)
                                # The worker also holds the exclusive on-disk lock, including on disconnect.
                                while client.recv(256):
                                    pass
                            except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
                                try:
                                    client.sendall(("ERR " + str(error) + "\n").encode())
                                except OSError:
                                    pass
                    if process.poll() != 0:
                        raise RuntimeError("管理対象MPDが異常終了しました")
            finally:
                if process is not None and process.poll() is None:
                    process.terminate()
                    try:
                        process.wait(timeout=6)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.wait()
                args.control.unlink(missing_ok=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("state", "state-file", "mpd-socket", "control"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    args.command = args.command[1:] if args.command[:1] == ["--"] else args.command
    try:
        supervise(args)
    except KeyboardInterrupt:
        pass
