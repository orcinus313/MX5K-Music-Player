#!/usr/bin/env python3
"""Exercise the ReplayGain worker with an isolated copy of synthetic media."""
import argparse
import contextlib
import importlib
import io
import json
import os
from pathlib import Path
import resource
import shutil
import signal
import subprocess
import sys
import time
from unittest.mock import patch

worker = importlib.import_module("gkd-replaygain-worker")
core = worker.core


def run(args):
    work = args.work
    work.mkdir(mode=0o700)
    library = work / "music"
    shutil.copytree(args.fixtures, library)
    state = work / "state"
    state.mkdir(mode=0o700)
    socket = work / "mpd"
    control = work / "control"
    os.environ["GKD_MPD_MAINTENANCE"] = str(control)
    state_file = work / "mpd.state"
    config = work / "mpd.conf"
    config.write_text(
        f'music_directory "{library}"\ndb_file "{work / "db"}"\n'
        f'state_file "{state_file}"\nrestore_paused "yes"\n'
        f'bind_to_address "{socket}"\naudio_output {{\n type "null"\n name "Test"\n}}\n'
    )
    prefix = work / "qemu-prefix"
    (prefix / "proc/self").mkdir(parents=True)
    (prefix / "proc/self/status").write_text("Name:\tmpd\nThreads:\t1\n")
    for entry in args.mpd_root.iterdir():
        if entry.name != "proc":
            (prefix / entry.name).symlink_to(entry)
    media = sorted(path for path in library.rglob("*") if path.is_file())
    relative = {path.relative_to(library).as_posix(): path for path in media}
    original = {name: core.sha(path) for name, path in relative.items()}
    common = {"root": library, "state": state, "socket": socket, "scanner": str(args.scanner),
              "decoder": str(args.decoder), "album": 1}

    def call(verb, namespace, expect=""):
        command = [sys.executable, worker.__file__, verb]
        for key, value in vars(namespace).items():
            command.extend(("--" + key, str(value)))
        start = time.monotonic()
        usage = resource.getrusage(resource.RUSAGE_CHILDREN)
        result = subprocess.run(command, capture_output=True, text=True, check=True, timeout=180)
        after = resource.getrusage(resource.RUSAGE_CHILDREN)
        elapsed = time.monotonic() - start
        cpu = after.ru_utime + after.ru_stime - usage.ru_utime - usage.ru_stime
        print(f"{verb}: elapsed={elapsed:.3f}s cpu={cpu:.3f}s CPU/wall={cpu / elapsed:.2f} peak-child={after.ru_maxrss}KiB", flush=True)
        (namespace.request.parent / (verb + ".log")).write_text(result.stdout + result.stderr)
        if verb == "save":
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                try:
                    core.mpd_request(socket, "status")
                    break
                except (OSError, RuntimeError):
                    time.sleep(0.04)
        if expect and expect not in result.stdout:
            raise AssertionError(result.stdout + result.stderr)
        return result.stdout

    def job(name, selection, **options):
        directory = state / name
        directory.mkdir(mode=0o700)
        request = directory / "request.json"
        request.write_text(json.dumps(selection, ensure_ascii=False))
        return argparse.Namespace(**{**common, "request": request, **options})

    def unchanged(selection):
        for name in selection:
            assert core.sha(relative[name]) == original[name], name

    with (work / "mpd.log").open("wb") as log, subprocess.Popen([
        sys.executable, str(Path(worker.__file__).with_name("gkd-mpd-maintenance.py")),
        "--state", str(state), "--state-file", str(state_file), "--mpd-socket", str(socket),
        "--control", str(control), "--", str(args.qemu), "-L", str(prefix), str(args.mpd_root / "usr/bin/mpd"),
        "--no-daemon", "--stderr", str(config),
    ], stdout=log, stderr=log) as mpd:
        try:
            deadline = time.monotonic() + 12
            while not socket.is_socket() and mpd.poll() is None and time.monotonic() < deadline:
                time.sleep(0.03)
            assert socket.is_socket(), (work / "mpd.log").read_text()
            core.mpd_request(socket, "update")
            selected = [x for x in relative if not x.startswith("保護/")]
            test = job("all-formats", selected)
            progress = call("scan", test, f"D\t{len(selected)}\t")
            processed = [int(line.split("\t")[1]) for line in progress.splitlines()
                         if line.startswith("P\t") and line.endswith("\t解析中")]
            assert processed == list(range(len(selected) + 1))
            unchanged(selected)
            rows = json.loads(test.request.with_name("plan.json").read_text())["rows"]
            if "2020" in {x.split("/")[0] for x in selected}:
                groups = {year: {row["album"]["gain_db"] for row in rows if row["uri"].startswith(year + "/")}
                          for year in ("2020", "2026")}
                assert all(len(values) == 1 for values in groups.values()) and groups["2020"] != groups["2026"], groups
                print("PASS album folder isolation", flush=True)
            protect = [x for x in relative if x.startswith("保護/")]
            if protect:
                call("scan", job("protected", protect, album=0), "D\t0")
                unchanged(protect)
                print("PASS protected / read-only / unsupported", flush=True)
            pending = state / "pending-failure.json"
            row = rows[0]
            path = relative[row["uri"]]
            with patch.object(worker.shutil, "disk_usage", return_value=shutil._ntuple_diskusage(1, 1, 0)):
                try:
                    worker.save_file(test, row, pending, lambda: None)
                    raise AssertionError("space check missing")
                except OSError:
                    unchanged([row["uri"]])
            print("PASS low space", flush=True)
            conflict = path.with_name("競合用.flac")
            shutil.copy2(path, conflict)
            stale = job("conflict", [conflict.relative_to(library).as_posix()], album=0)
            call("scan", stale, "D\t1")
            with conflict.open("ab") as file:
                file.write(b"Concurrent edit")
            changed = core.sha(conflict)
            call("save", stale, "S\t0\t1\t0")
            assert core.sha(conflict) == changed
            print("PASS stale preview / concurrent edit", flush=True)
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                try:
                    core.mpd_request(socket, "status")
                    break
                except (OSError, RuntimeError):
                    time.sleep(0.04)
            conflict.unlink()
            shutil.copy2(path, conflict)
            race = job("exchange-race", [conflict.relative_to(library).as_posix()], album=0)
            call("scan", race, "D\t1")
            race_row = json.loads(race.request.with_name("plan.json").read_text())["rows"][0]
            exchange = worker.exchange
            expected = conflict.read_bytes() + b"Late concurrent edit"
            exchanged = False

            def late_exchange(first, second):
                nonlocal exchanged
                if not exchanged:
                    exchanged = True
                    other = conflict.with_suffix(".edit")
                    other.write_bytes(expected)
                    os.replace(other, conflict)
                exchange(first, second)

            with patch.object(worker, "exchange", side_effect=late_exchange):
                try:
                    worker.save_file(race, race_row, pending, lambda: None)
                    raise AssertionError("late conflict guard missing")
                except RuntimeError as error:
                    assert "競合" in str(error), error
            assert conflict.read_bytes() == expected and not pending.exists()
            conflict.unlink()
            print("PASS concurrent edit at exchange / rollback", flush=True)
            core.mpd_request(socket, "rescan")
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                if "file: " + row["uri"] in core.mpd_request(socket, "listall"):
                    break
                time.sleep(0.05)
            core.mpd_request(socket, 'add "' + row["uri"] + '"')
            try:
                worker.mpd_idle_for(test, row["uri"])
                raise AssertionError("queue protection missing")
            except ValueError as error:
                assert "キュー" in str(error), error
                unchanged([row["uri"]])
            core.mpd_request(socket, "clear")
            print("PASS MPD queued-track guard", flush=True)
            pid = os.fork()
            if pid == 0:
                worker.set_tags = lambda *_: os.kill(os.getpid(), signal.SIGKILL)
                try:
                    worker.save_file(test, row, pending, lambda: None)
                finally:
                    os._exit(3)
            _, killed = os.waitpid(pid, 0)
            assert os.WIFSIGNALED(killed) and pending.is_file()
            unchanged(selected)
            call("recover", test, "V\t1")
            staged = Path(json.loads(pending.read_text())["temporary"])
            assert any(staged.iterdir())
            print("PASS SIGKILL during write / journal discovery / original retained", flush=True)
            shutil.rmtree(staged)  # The fixture and the fault above prove the exchange did not execute.
            pending.unlink()
            before = {name: (relative[name].stat(), core.tag_snapshot(relative[name])[1:],
                             worker.pcm(test, relative[name])) for name in selected}
            call("save", test, f"S\t{len(selected)}\t0\t0")
            for name in selected:
                path = relative[name]
                st, tags, pcm = before[name]
                new = path.stat()
                assert (new.st_uid, new.st_gid, new.st_mode, new.st_mtime_ns) == (
                    st.st_uid, st.st_gid, st.st_mode, st.st_mtime_ns), name
                assert tags == core.tag_snapshot(path)[1:] and pcm == worker.pcm(test, path), name
                assert core.sha(path) != original[name], name
            unchanged(protect)
            print(f"PASS verified replacement, existing metadata, art, PCM, permissions: {len(selected)} files", flush=True)
            assert not list(state.glob("pending-*.json"))
            retry = library / "MPD更新エラー.flac"
            shutil.copy2(args.fixtures / selected[0], retry)
            request = job("mpd-reload-error", [retry.name], album=0)
            call("scan", request, "D\t1")
            talk = core.mpd_request

            def reject_rescan(endpoint, message):
                if message.startswith("rescan "):
                    raise RuntimeError("Injected MPD rescan error")
                return talk(endpoint, message)

            transcript = io.StringIO()
            with patch.object(core, "mpd_request", side_effect=reject_rescan), contextlib.redirect_stdout(transcript):
                worker.save(request, state)
            assert "S\t1\t0\t1" in transcript.getvalue() and core.tag_snapshot(retry)[0]
            print("PASS distinguish successful save from failed MPD rescan", flush=True)

            if protect:
                marker = work / "scanner-started"
                slow = work / "slow-scanner"
                slow.write_text('#!/bin/sh\nprintf "%s" "$$" > "' + str(marker) + '"\nexec sleep 120\n')
                slow.chmod(0o700)
                cancel = job("cancel", [selected[0]], album=0, scanner=slow)
                cmd = [sys.executable, worker.__file__, "scan"]
                for key, value in vars(cancel).items():
                    cmd.extend(("--" + key, str(value)))
                cancel_path = relative[selected[0]]
                source_sha = core.sha(cancel_path)
                for kill_parent in (False, True):
                    marker.unlink(missing_ok=True)
                    parent_code = ("import os, subprocess, sys; "
                                   "sys.exit(subprocess.call(sys.argv[1:]+['--parent', str(os.getpid())]))")
                    with subprocess.Popen(
                        [sys.executable, "-c", parent_code, *cmd] if kill_parent else cmd,
                        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                    ) as child:
                        try:
                            deadline = time.monotonic() + 10
                            while (not marker.exists() or not marker.read_text()) and time.monotonic() < deadline:
                                time.sleep(0.05)
                            scanner_pid = int(marker.read_text())
                            competing = subprocess.run(cmd, capture_output=True, text=True, timeout=5)
                            assert competing.returncode == 1 and "X\t" in competing.stdout
                            child.send_signal(signal.SIGKILL if kill_parent else signal.SIGTERM)
                            child.wait(timeout=8)
                            deadline = time.monotonic() + 8
                            while Path(f"/proc/{scanner_pid}").exists() and time.monotonic() < deadline:
                                time.sleep(0.05)
                            assert not Path(f"/proc/{scanner_pid}").exists()
                            assert core.sha(cancel_path) == source_sha
                        finally:
                            if child.poll() is None:
                                child.kill()
                print("PASS scan cancellation / UI parent death", flush=True)

        finally:
            mpd.terminate()
            mpd.wait(timeout=10)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    for option in ("work", "fixtures", "scanner", "decoder", "qemu", "mpd-root"):
        cli.add_argument("--" + option, type=Path, required=True)
    run(cli.parse_args())
