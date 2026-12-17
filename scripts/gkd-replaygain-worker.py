#!/usr/bin/env python3
"""UI ReplayGain worker. Each output event is one tab-separated line."""
import argparse
import ctypes
from contextlib import contextmanager
import fcntl
import importlib
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile

import mutagen

core = importlib.import_module("gkd-replaygain")


def emit(kind, *fields):
    def clean(field):
        return str(field).replace("\t", " ").replace("\r", " ").replace("\n", " ")
    print("\t".join((kind, *map(clean, fields))), flush=True)


def terminate(*_):
    raise KeyboardInterrupt


def bind_to_ui(parent):
    if not parent:
        return
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.prctl(1, signal.SIGTERM, 0, 0, 0) or os.getppid() != parent:
        raise RuntimeError("UI process is unavailable")


def fingerprint(path):
    st = path.stat(follow_symlinks=False)
    if not stat.S_ISREG(st.st_mode):
        raise ValueError("通常ファイルではありません")
    return [st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns]


def inspect(path):
    from mutagen.flac import FLAC
    from mutagen.mp3 import MP3
    from mutagen.mp4 import MP4
    from mutagen.oggvorbis import OggVorbis

    formats = {".flac": FLAC, ".mp3": MP3, ".m4a": MP4, ".ogg": OggVorbis}
    state = core.source_state(path)
    expected = formats.get(path.suffix.lower())
    existing, _, _ = core.tag_snapshot(path) if expected else ({}, {}, [])
    if expected and not isinstance(mutagen.File(path), expected):
        state["blocked"] = "拡張子と内容が対応するタグ形式ではありません"
    def scalar(value):
        if isinstance(value, (tuple, list)):
            value = ", ".join(scalar(v) for v in value)
        if isinstance(value, bytes):
            value = value.decode("utf-8", "replace")
        return str(value)
    return {**state, "existing": {key: scalar(value) for key, value in existing.items()},
            "identity": fingerprint(path)}


def write_json(path, data):
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".json-", delete=False) as stream:
        temporary = Path(stream.name)
        try:
            stream.write(json.dumps(data, ensure_ascii=False).encode())
            stream.flush()
            os.fsync(stream.fileno())
            os.replace(temporary, path)
            core.flush_dir(path.parent)
        finally:
            temporary.unlink(missing_ok=True)


def read_results(args):
    if args.album not in (0, 1):
        raise ValueError("解析方法が無効です")
    requested = json.loads(args.request.read_text())
    if (not isinstance(requested, list) or not requested
            or not all(isinstance(uri, str) for uri in requested)
            or len(requested) != len(set(requested))):
        raise ValueError("解析対象が無効です")
    emit("P", 0, len(requested), "解析中")
    rows, groups = [], {}
    for i, name in enumerate(requested, 1):
        row = {"uri": name, "reason": "", "measurement": None, "existing": {}}
        try:
            path = core.resolve(args.root, name)
            if path.suffix.lower() not in core.SCAN_FORMATS:
                raise ValueError("解析対象外の形式")
            source = inspect(path)
            if args.socket and "state: play" in core.mpd_request(args.socket, "status"):
                if "file: " + name in core.mpd_request(args.socket, "currentsong"):
                    raise ValueError("MPDで再生中")
            values, _ = core.rsgain(args.scanner, [path], False)
            if fingerprint(path) != source["identity"] or core.sha(path) != source["sha256"]:
                raise ValueError("解析中に変更されました")
            row.update(source)
            row["measurement"] = values[path.name]
            row["reason"] = source["blocked"]
            groups.setdefault(path.parent, []).append(row)
        except (RuntimeError, ValueError, OSError) as exc:
            row["reason"] = str(exc)
        rows.append(row)
        emit("P", i, len(requested), "解析中")
    complete = all(row["measurement"] is not None for row in rows)
    if args.album:
        emit("P", len(rows), len(rows), "アルバム解析中")
        for group in groups.values():
            paths = [core.resolve(args.root, row["uri"]) for row in group]
            try:
                results, _ = core.rsgain(args.scanner, paths, True)
                for row, path in zip(group, paths):
                    if (fingerprint(path) != row["identity"] or core.sha(path) != row["sha256"]):
                        raise ValueError("アルバム解析中に変更されました")
                    row["album"] = results["Album"]
                    row["measurement"] = results[path.name]
            except (RuntimeError, ValueError, OSError) as exc:
                for row in group:
                    row["reason"] = str(exc)
                    row.pop("album", None)
        # Unsupported/error tracks make album-wide tags ambiguous.
        if not complete:
            for row in rows:
                row.setdefault("reason", "")
                row["reason"] = row["reason"] or "解析対象にエラーまたは非対応曲があります"
    for row in rows:
        track, album = row["measurement"] or {}, row.get("album", {})
        tags = " / ".join(f"{key}={value}" for key, value in row["existing"].items())
        emit("R", row["uri"], track.get("gain_db", "—"), track.get("peak", "—"),
             album.get("gain_db", "—"), album.get("peak", "—"), tags, row["reason"])
    write_json(args.request.with_name("plan.json"), {"root": str(args.root), "rows": rows})
    eligible = sum(bool(row["measurement"]) and not row["reason"] for row in rows)
    emit("D", eligible, "確認画面へ")


def expected_values(row):
    result = {}
    for kind, data in (("TRACK", row["measurement"]), ("ALBUM", row.get("album"))):
        if data:
            result[f"REPLAYGAIN_{kind}_GAIN"] = f'{data["gain_db"]:+.2f} dB'
            result[f"REPLAYGAIN_{kind}_PEAK"] = f'{data["peak"]:.6f}'
    return result


def set_tags(path, values):
    from mutagen.id3 import ID3, TXXX
    from mutagen.mp4 import MP4, MP4FreeForm

    audio = mutagen.File(path)
    if audio is None:
        raise ValueError("タグ形式を認識できません")
    if audio.tags is None:
        audio.add_tags()
    if isinstance(audio.tags, ID3):
        version = audio.tags.version[1]
        if version not in (3, 4):
            raise ValueError("未検証のID3バージョンです")
        for key, value in values.items():
            audio.tags.add(TXXX(encoding=3, desc=key, text=[value]))
        # Keep legacy ID3v1 bytes even when the v2 fields differ.
        with path.open("rb") as stream:
            stream.seek(-128, os.SEEK_END)
            legacy = stream.read()
        audio.save(v2_version=version, v1=0)
        if legacy.startswith(b"TAG"):
            with path.open("ab") as stream:
                stream.write(legacy)
    elif isinstance(audio, MP4):
        for key, value in values.items():
            audio.tags[f"----:com.apple.iTunes:{key}"] = [MP4FreeForm(value.encode("ascii"))]
        audio.save()
    else:
        for key, value in values.items():
            audio.tags[key] = [value]
        audio.save()


def pcm(args, path):
    command = [args.decoder, "-nostdin", "-v", "error", "-i", str(path), "-map", "0:a:0",
               "-map_metadata", "-1", "-vn", "-c:a", "pcm_f64le", "-f", "wav", "-"]
    import hashlib

    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=None) as child:
        try:
            result = hashlib.file_digest(child.stdout, "sha256").digest()
            if child.wait():
                raise RuntimeError("全精度PCMを検証できません")
            return result
        finally:
            if child.poll() is None:
                child.terminate()


def mpd_idle_for(args, uri):
    if not args.socket:
        raise ValueError("保存には専用のMPD接続が必要です")
    if ("file: " + uri in core.mpd_request(args.socket, "playlistinfo")
            or "file: " + uri in core.mpd_request(args.socket, "currentsong")):
        raise ValueError("再生キューから対象曲を外してください")


@contextmanager
def mpd_offline(args, state):
    address = os.environ.get("GKD_MPD_MAINTENANCE")
    if not address:
        raise ValueError("専用MPDの停止を保証できないため保存を中止しました")
    with socket.socket(socket.AF_UNIX) as channel, (state / "mpd-ownership.lock").open("a") as lock:
        channel.settimeout(20)
        channel.connect(address)
        channel.sendall(b"save\n")
        with channel.makefile("rb") as response:
            answer = response.readline(4096)
        if answer != b"OK\n":
            raise ValueError(answer.decode(errors="replace").strip() or "MPDとの排他を確立できません")
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        channel.setblocking(False)
        # The supervisor also guards every MPD startup with a shared lock.
        def check():
            try:
                channel.recv(1, socket.MSG_PEEK | socket.MSG_DONTWAIT)
            except BlockingIOError:
                return
            raise RuntimeError("MPDの保存許可が失われました")

        check()
        yield check


@contextmanager
def write_leases(*files):
    interrupted = False

    def breaking(*_):
        nonlocal interrupted
        interrupted = True

    previous = signal.signal(signal.SIGIO, breaking)
    leased = []
    try:
        for file in files:
            fcntl.fcntl(file, fcntl.F_SETLEASE, fcntl.F_WRLCK)
            leased.append(file)

        def check():
            if interrupted or any(fcntl.fcntl(file, fcntl.F_GETLEASE) != fcntl.F_WRLCK for file in leased):
                raise RuntimeError("別プロセスのファイルアクセスを検出しました")

        yield check
    finally:
        for file in reversed(leased):
            fcntl.fcntl(file, fcntl.F_SETLEASE, fcntl.F_UNLCK)
        signal.signal(signal.SIGIO, previous)


def xattrs(path):
    return {key: os.getxattr(path, key) for key in os.listxattr(path)}


def exchange(first, second):
    # musl does not guarantee a glibc-style renameat2 symbol.
    libc = ctypes.CDLL(None, use_errno=True)
    a, b = os.fsencode(first), os.fsencode(second)
    if hasattr(libc, "renameat2"):
        result = libc.renameat2(-100, a, -100, b, 2)
    else:
        numbers = {"aarch64": 276, "x86_64": 316}
        number = numbers.get(os.uname().machine)
        if number is None:
            raise RuntimeError("原子的交換に対応していません")
        result = libc.syscall(number, -100, a, -100, b, 2)
    if result:
        error = ctypes.get_errno()
        raise OSError(error, os.strerror(error))


def save_file(args, row, pending, check_offline):
    path = core.resolve(args.root, row["uri"])
    if path.suffix.lower() not in core.WRITE_FORMATS:
        raise ValueError("書き込み対象外の形式")
    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NOFOLLOW), "rb") as source:
        fcntl.flock(source, fcntl.LOCK_EX | fcntl.LOCK_NB)
        st = os.fstat(source.fileno())
        if st.st_nlink != 1 or not st.st_mode & 0o222 or not os.access(path, os.W_OK):
            raise ValueError("書き込みできません、または複数の名前で共有されています")
        current = inspect(path)
        if any(current[k] != row[k] for k in ("identity", "sha256")) or current["blocked"]:
            raise ValueError("解析後に元ファイルが変更されたか、保護されています")
        if shutil.disk_usage(path.parent).free < st.st_size * 2 + 65536:
            raise OSError("一時コピーに必要な空き容量がありません")
        check_offline()
        # Record the destination safely before creating any temporary audio.
        # A private directory in the same parent makes EXCHANGE same-FS.
        temporary = path.parent / (".gkd-rg-" + pending.stem)
        stage = temporary / ("replacement" + path.suffix.lower())
        data = {"uri": row["uri"], "temporary": str(temporary), "original": row["sha256"],
                "phase": "preparing"}
        write_json(pending, data)
        committed = False
        safe_cleanup = True
        created = False
        try:
            temporary.mkdir(mode=0o700)
            created = True
            attrs = xattrs(path)
            with stage.open("xb") as dest:
                shutil.copyfileobj(source, dest)
            if core.sha(stage) != row["sha256"]:
                raise RuntimeError("一時コピーがプレビューと一致しません")
            _, prior_tags, prior_art = core.tag_snapshot(stage)
            values = expected_values(row)
            before_pcm = pcm(args, stage)
            set_tags(stage, values)
            readback, tags, art = core.tag_snapshot(stage)
            if (prior_tags, prior_art) != (tags, art) or before_pcm != pcm(args, stage):
                raise RuntimeError("既存タグ、アート、またはPCMが変化しました")
            for key, expected in values.items():
                actual = [v for k, v in readback.items() if k.endswith(key.lower())]
                if len(actual) != 1:
                    raise RuntimeError("ReplayGainタグを読み戻せません")
                value = actual[0]
                if isinstance(value, (list, tuple)):
                    value, = value
                if isinstance(value, bytes):
                    value = value.decode("ascii")
                if str(value) != expected:
                    raise RuntimeError("ReplayGainタグの数値が一致しません")
            data["replacement"] = core.sha(stage)
            if (stage.stat().st_uid, stage.stat().st_gid) != (st.st_uid, st.st_gid):
                os.chown(stage, st.st_uid, st.st_gid)
            os.chmod(stage, stat.S_IMODE(st.st_mode))
            for key, value in attrs.items():
                os.setxattr(stage, key, value)
            os.utime(stage, ns=(st.st_atime_ns, st.st_mtime_ns))
            state = stage.stat()
            if (state.st_uid, state.st_gid, stat.S_IMODE(state.st_mode),
                    state.st_atime_ns, state.st_mtime_ns, xattrs(stage)) != (
                    st.st_uid, st.st_gid, stat.S_IMODE(st.st_mode),
                    st.st_atime_ns, st.st_mtime_ns, attrs):
                raise RuntimeError("所有者、権限、時刻または拡張属性の照合に失敗しました")
            core.flush(stage)
            core.flush_dir(temporary)
            core.flush_dir(path.parent)
            data["phase"] = "ready"
            write_json(pending, data)
            if fingerprint(path) != row["identity"] or core.sha(path) != row["sha256"]:
                raise ValueError("最後の照合で元ファイルの変更を検出しました")
            # Leases exclude file opens during the commit. Renames by other
            # processes do not honor leases, so verify both inode names after exchange.
            with stage.open("rb") as replacement, write_leases(source, replacement) as check_leases:
                check_offline()
                check_leases()
                if fingerprint(path) != row["identity"] or stage.stat().st_ino != state.st_ino:
                    raise ValueError("最後の照合で元ファイルが変更されました")
                safe_cleanup = False
                try:
                    exchange(path, stage)
                except OSError:
                    safe_cleanup = True
                    raise
                backup = stage.stat(follow_symlinks=False)
                now = path.stat(follow_symlinks=False)
                replaced = (now.st_dev, now.st_ino) == (state.st_dev, state.st_ino)
                valid_backup = (backup.st_dev, backup.st_ino, backup.st_size, backup.st_mtime_ns) == (
                    st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns)
                try:
                    check_leases()
                    if not replaced or not valid_backup:
                        raise RuntimeError("交換中に競合更新を検出しました")
                    core.flush_dir(path.parent)
                    core.flush_dir(temporary)
                    check_leases()
                    if path.stat(follow_symlinks=False).st_ino != state.st_ino:
                        raise RuntimeError("同期中に置き換え先が変更されました")
                except RuntimeError:
                    if replaced and path.stat(follow_symlinks=False).st_ino == state.st_ino:
                        exchange(path, stage)
                        core.flush_dir(path.parent)
                        core.flush_dir(temporary)
                        safe_cleanup = True
                    raise
                data["phase"] = "synced"
                write_json(pending, data)
            committed = True
        finally:
            if committed or safe_cleanup:
                try:
                    if created:
                        stage.unlink(missing_ok=True)
                        temporary.rmdir()
                        core.flush_dir(path.parent)
                    pending.unlink(missing_ok=True)
                    core.flush_dir(pending.parent)
                except OSError as error:
                    if not committed:
                        raise
                    emit("E", row["uri"], f"タグ同期済み・一時データの後処理失敗: {error}")
        return committed


def save(args, state):
    plan = json.loads(args.request.with_name("plan.json").read_text())
    if plan["root"] != str(args.root):
        raise ValueError("プレビューとライブラリが一致しません")
    rows = [row for row in plan["rows"] if not row["reason"] and row["measurement"]]
    if not rows:
        raise ValueError("書き込み可能な曲がありません")
    if any(state.glob("pending-*.json")):
        raise ValueError("未完了の保存があります。元データと一時コピーを確認してください")
    for row in rows:
        mpd_idle_for(args, row["uri"])
    saved, failures, db_error = [], 0, 0
    emit("P", 0, len(rows), "MPD停止を確認中")
    with mpd_offline(args, state) as check_offline:
        for i, row in enumerate(rows, 1):
            try:
                if save_file(args, row, state / f"pending-{args.request.parent.name}-{i}.json", check_offline):
                    saved.append(row["uri"])
            except (RuntimeError, OSError, ValueError) as exc:
                failures += 1
                emit("E", row["uri"], str(exc))
            emit("P", i, len(rows), "タグ検証・同期")
            if any(state.glob("pending-*.json")):
                failures += len(rows) - i
                emit("E", row["uri"], "未完了の保存を検出したため残りの処理を中止しました")
                break
    if saved:
        import time

        for _ in range(60):
            try:
                core.mpd_request(args.socket, "status")
                break
            except (RuntimeError, OSError):
                time.sleep(0.1)
        for uri in saved:
            encoded = uri.replace(chr(92), chr(92) * 2).replace('"', chr(92) + '"')
            try:
                core.mpd_request(args.socket, f'rescan "{encoded}"')
            except (RuntimeError, OSError, ValueError) as exc:
                db_error += 1
                emit("E", uri, f"タグ同期済み・MPD再読込要求失敗: {exc}")
    emit("S", len(saved), failures, db_error)


def run():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("verb", choices=("recover", "scan", "save"))
    cli.add_argument("--root", type=Path, required=True)
    cli.add_argument("--state", type=Path, required=True)
    cli.add_argument("--request", type=Path)
    cli.add_argument("--socket", type=Path)
    cli.add_argument("--scanner", default="/usr/bin/rsgain")
    cli.add_argument("--decoder", default="/usr/bin/ffmpeg")
    cli.add_argument("--album", default=0, type=int)
    cli.add_argument("--parent", default=0, type=int)
    cli.add_argument("--nice", default=10, choices=range(0, 20), type=int)
    args = cli.parse_args()
    os.umask(0o077)
    signal.signal(signal.SIGTERM, terminate)
    signal.signal(signal.SIGINT, terminate)
    bind_to_ui(args.parent)
    args.root = args.root.resolve(strict=True)
    state = args.state.resolve(strict=True)
    with (state / "worker.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if args.verb == "recover":
            journals = sorted(state.glob("pending-*.json"))
            for path in journals:
                emit("E", path.name, "未完了の保存。記録と一時コピーを保持しています")
            emit("V", len(journals))
            return
        if not args.request or args.request.resolve().parent.parent != state:
            raise ValueError("作業ディレクトリが無効です")
        if args.verb == "scan":
            os.nice(args.nice)
            read_results(args)
        else:
            save(args, state)


if __name__ == "__main__":
    try:
        run()
    except KeyboardInterrupt:
        emit("X", "中断しました")
        raise SystemExit(130)
    except (OSError, RuntimeError, ValueError, KeyError) as error:
        emit("X", str(error))
        raise SystemExit(1)
