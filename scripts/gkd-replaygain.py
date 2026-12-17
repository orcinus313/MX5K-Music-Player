#!/usr/bin/env python3
"""Preview ReplayGain and publish verified tagged copies on a Linux host."""
import argparse
import ctypes
import errno
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import signal
import socket
import stat
import subprocess
import sys
import tempfile
import time


WRITE_FORMATS = {".flac", ".mp3", ".ogg", ".m4a"}
SCAN_FORMATS = WRITE_FORMATS | {".wav"}


def sha(path):
    with path.open("rb") as data:
        return hashlib.file_digest(data, "sha256").hexdigest()


def resolve(root, selection):
    path = Path(selection)
    if path.is_absolute() or ".." in path.parts or any(
        any(ord(c) < 32 or ord(c) == 127 for c in part) for part in path.parts
    ):
        raise ValueError(f"Unsupported relative path: {selection!r}")
    current = root
    for part in path.parts:
        current /= part
        if current.is_symlink():
            raise ValueError(f"Symbolic links are excluded: {current}")
    if not current.exists():
        raise ValueError(f"Missing path: {current}")
    return current


def gain_key(name):
    k = name.casefold()
    return "replaygain_" in k or "r128_" in k or k.startswith("rva2")


def tag_snapshot(path):
    import mutagen

    media = mutagen.File(path)
    if media is None:
        raise ValueError(f"Cannot inspect existing metadata: {path}")
    tags = media.tags or {}
    existing, other = {}, {}
    for key, value in tags.items():
        if gain_key(key):
            existing[key.casefold()] = getattr(value, "text", value)
        elif hasattr(value, "data"):
            other[key.casefold()] = [repr(value), hashlib.sha256(value.data).hexdigest()]
        else:
            other[key.casefold()] = repr(value)
    pictures = [hashlib.sha256(pic.write()).hexdigest() for pic in getattr(media, "pictures", ())]
    return existing, other, pictures


def source_state(path):
    info = path.stat()
    if not stat.S_ISREG(info.st_mode):
        raise ValueError(f"Not a regular file: {path}")
    existing = {}
    if path.suffix.lower() in WRITE_FORMATS:
        existing = tag_snapshot(path)[0]
    reason = ("format" if path.suffix.lower() not in WRITE_FORMATS else
              "existing tags" if existing else "read only" if not info.st_mode & 0o222 else "")
    if not reason and path.suffix.lower() == ".ogg":
        from mutagen.oggvorbis import OggVorbis
        import mutagen

        if not isinstance(mutagen.File(path), OggVorbis):
            reason = "only Ogg Vorbis can be written"
    return {"sha256": sha(path), "blocked": reason}


def command_capture(argv):
    with subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=None,
                          start_new_session=True, text=True,
                          env={**os.environ, "LC_ALL": "C"}) as process:
        try:
            stdout, _ = process.communicate()
        except KeyboardInterrupt:
            os.killpg(process.pid, signal.SIGTERM)
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait()
            raise
        if process.returncode:
            raise RuntimeError(f"rsgain failed with exit code {process.returncode}")
        return stdout


def rsgain(scanner, paths, album, write=False):
    before = time.monotonic()
    command = [scanner, "custom", "-O", "-s", "i" if write else "s",
               "-l", "-18", "-c", "a", "-m", "-1"]
    if album:
        command.append("-a")
    records = {}
    for line in command_capture([*command, "--", *map(str, paths)]).splitlines():
        fields = line.split("\t")
        if len(fields) == 7 and fields[0] != "Filename":
            gain, peak = float(fields[2]), float(fields[3])
            if not math.isfinite(gain) or not math.isfinite(peak) or peak < 0:
                raise RuntimeError("Invalid rsgain output")
            if fields[0] in records:
                raise RuntimeError("Duplicate rsgain result")
            records[fields[0]] = {"gain_db": gain, "peak": peak}
    expected = {p.name for p in paths} | ({"Album"} if album else set())
    if records.keys() != expected:
        raise RuntimeError(f"Incomplete rsgain result: {sorted(expected - records.keys())}")
    return records, time.monotonic() - before


def groups_for(root, scope, selection):
    selected = resolve(root, selection)
    if scope == "track":
        files = [selected]
        if not selected.is_file() or selected.suffix.lower() not in SCAN_FORMATS:
            raise ValueError("Supported scan inputs: FLAC, MP3, Ogg, M4A, WAV")
    else:
        if not selected.is_dir():
            raise ValueError("Select an album or folder directory")
        entries = selected.iterdir() if scope == "album" else selected.rglob("*")
        files = []
        for path in sorted(entries):
            if path.is_symlink() or not path.is_file():
                continue
            if path.suffix.lower() in SCAN_FORMATS:
                files.append(path)
            elif path.suffix.lower() == ".aac":
                print(f"解析対象外 (ADTS AAC): {path.relative_to(root)}", file=sys.stderr)
    groups = {}
    for path in files:
        key = str(path.relative_to(root))
        resolve(root, key)
        groups.setdefault(str(path.parent.relative_to(root)), []).append(path)
    if not groups:
        raise ValueError("No supported audio files")
    return groups


def mpd_request(endpoint, message):
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(3)
        client.connect(str(endpoint))
        with client.makefile("rb") as response:
            if not response.readline().startswith(b"OK MPD "):
                raise RuntimeError("Invalid MPD greeting")
            client.sendall((message + "\n").encode())
            result = []
            for line in response:
                decoded = line.decode().rstrip("\n")
                if decoded == "OK":
                    return result
                if decoded.startswith("ACK"):
                    raise RuntimeError(decoded)
                result.append(decoded)
    raise RuntimeError("MPD request was interrupted")


def preview(args):
    root = args.root.resolve(strict=True)
    if args.plan.resolve().is_relative_to(root):
        raise ValueError("Save the plan outside the source library")
    groups = groups_for(root, args.scope, args.selection)
    result = {"schema": 1, "source": str(root), "scope": args.scope, "groups": []}
    for number, (folder, paths) in enumerate(groups.items(), 1):
        print(f"[{number}/{len(groups)}] 分析中 {folder} ({len(paths)} tracks)", file=sys.stderr)
        if args.mpd_socket and "state: play" in mpd_request(args.mpd_socket, "status"):
            current = mpd_request(args.mpd_socket, "currentsong")
            if any("file: " + str(path.relative_to(root)) in current for path in paths):
                raise ValueError("選択曲をMPDで再生中です")
        states = [source_state(p) for p in paths]
        by_name, seconds = rsgain(args.scanner, paths, args.scope != "track")
        entry = {"folder": folder, "album": by_name.get("Album"), "seconds": seconds, "tracks": []}
        for path, state in zip(paths, states):
            if sha(path) != state["sha256"]:
                raise RuntimeError(f"Input changed while scanning: {path}")
            entry["tracks"].append({"path": str(path.relative_to(root)), **state, **by_name[path.name]})
        result["groups"].append(entry)
    with args.plan.open("x", encoding="utf-8") as out:
        json.dump(result, out, ensure_ascii=False, indent=2)
        out.write("\n")
    print(json.dumps(result, ensure_ascii=False, indent=2))
    print(f"確認用 SHA-256 {sha(args.plan)}")


def pcm_digest(decoder, path):
    command = [decoder, "-nostdin", "-v", "error", "-i", str(path), "-map", "0:a:0",
               "-map_metadata", "-1", "-vn", "-c:a", "pcm_s16le", "-f", "wav", "-"]
    with subprocess.Popen(command, stdout=subprocess.PIPE) as handle:
        result = hashlib.file_digest(handle.stdout, "sha256").hexdigest()
        if handle.wait():
            raise RuntimeError(f"PCM verification failed: {path}")
    return result


def flush(path):
    with path.open("rb") as data:
        os.fsync(data.fileno())


def flush_dir(path):
    descriptor = os.open(path, os.O_DIRECTORY | os.O_RDONLY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def publish(source, destination):
    # A prior destination, including an empty directory, must survive.
    system = ctypes.CDLL(None, use_errno=True)
    rename = system.renameat2
    rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    at_cwd, no_replace = -100, 1
    if rename(at_cwd, os.fsencode(source), at_cwd, os.fsencode(destination), no_replace):
        code = ctypes.get_errno()
        raise OSError(code, os.strerror(code), destination)
    flush_dir(destination.parent)


def apply(args):
    raw = args.plan.read_bytes()
    if hashlib.sha256(raw).hexdigest() != args.confirm:
        raise ValueError("Confirmation does not match the preview")
    plan = json.loads(raw)
    if plan["schema"] != 1 or plan["scope"] not in {"track", "album", "folder"}:
        raise ValueError("Unknown plan format")
    root = Path(plan["source"]).resolve(strict=True)
    output = args.output.parent.resolve(strict=True) / args.output.name
    if (output.exists() or output.is_symlink() or output.is_relative_to(root)
            or root.is_relative_to(output)):
        raise ValueError("Require a new copy directory outside the source library")
    mpd_folder = None
    if args.mpd_socket:
        mpd_folder = str(output.relative_to(args.mpd_root.resolve(strict=True)))
        if any(ord(c) < 32 for c in mpd_folder):
            raise ValueError("Invalid path for MPD update")
    selected = []
    seen = set()
    for group in plan["groups"]:
        paths = []
        for entry in group["tracks"]:
            path = resolve(root, entry["path"])
            state = source_state(path)
            if state["blocked"]:
                raise ValueError(f"Protected ({state['blocked']}): {path}")
            if state["sha256"] != entry["sha256"]:
                raise ValueError(f"Preview is stale: {path}")
            if str(path.parent.relative_to(root)) != group["folder"] or path in seen:
                raise ValueError("Plan mixes or repeats album folders")
            seen.add(path)
            paths.append((path, entry))
        if not paths:
            raise ValueError("Empty plan group")
        selected.append((group, paths))
    if not selected:
        raise ValueError("Empty plan")
    if shutil.disk_usage(output.parent).free < sum(p.stat().st_size for p in seen) * 2:
        raise OSError(errno.ENOSPC, "Insufficient temporary storage")

    with tempfile.TemporaryDirectory(prefix=".gkd-replaygain-", dir=output.parent) as temp:
        scratch = Path(temp)
        for number, (group, tracks) in enumerate(selected, 1):
            copies = []
            for path, entry in tracks:
                clone = scratch / path.relative_to(root)
                clone.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, clone)
                if sha(clone) != entry["sha256"]:
                    raise RuntimeError(f"Input changed during copy: {path}")
                copies.append(clone)
            print(f"[{number}/{len(selected)}] コピーへ書き込み中 {group['folder']}", file=sys.stderr)
            records, _ = rsgain(args.scanner, copies, group["album"] is not None, write=True)
            if records.get("Album") != group["album"]:
                raise RuntimeError("Album measurement differs from preview")
            for (path, entry), clone in zip(tracks, copies):
                if records[clone.name] != {k: entry[k] for k in ("gain_db", "peak")}:
                    raise RuntimeError(f"Track measurement differs from preview: {path}")
                _, tags_before, art_before = tag_snapshot(path)
                gains, tags_after, art_after = tag_snapshot(clone)
                expected_gains = {"track_gain": entry["gain_db"], "track_peak": entry["peak"]}
                if group["album"] is not None:
                    expected_gains.update(album_gain=group["album"]["gain_db"],
                                          album_peak=group["album"]["peak"])
                for name, expected in expected_gains.items():
                    matches = [value for key, value in gains.items()
                               if key.endswith("replaygain_" + name)]
                    if len(matches) != 1:
                        raise RuntimeError(f"ReplayGain field {name} missing or ambiguous: {clone}")
                    value = matches[0]
                    if isinstance(value, (tuple, list)):
                        if len(value) != 1:
                            raise RuntimeError(f"ReplayGain field {name} is ambiguous: {clone}")
                        value = value[0]
                    if isinstance(value, bytes):
                        value = value.decode("ascii")
                    actual = float(str(value).split()[0])
                    tolerance = 0.0051 if name.endswith("_gain") else 0.00000051
                    if not math.isfinite(actual) or abs(actual - expected) > tolerance:
                        raise RuntimeError(f"Written ReplayGain field {name} differs from preview: {clone}")
                if (tags_before, art_before) != (tags_after, art_after):
                    raise RuntimeError(f"Non-ReplayGain metadata changed: {clone}")
                if pcm_digest(args.decoder, path) != pcm_digest(args.decoder, clone):
                    raise RuntimeError(f"PCM changed: {clone}")
                if sha(path) != entry["sha256"]:
                    raise RuntimeError(f"Source changed during verification: {path}")
                flush(clone)
        for folder, dirs, files in os.walk(scratch, topdown=False):
            flush_dir(Path(folder))
        publish(scratch, output)

    if args.mpd_socket:
        encoded = mpd_folder.replace("\\", "\\\\").replace('"', '\\"')
        try:
            mpd_request(args.mpd_socket, f'update "{encoded}"')
        except (OSError, RuntimeError) as exc:
            raise RuntimeError(f"コピー保存済み ({output})、MPD更新に失敗: {exc}") from exc
    print(f"検証済みコピー {output}")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    commands = cli.add_subparsers(dest="command", required=True)
    scan = commands.add_parser("analyze")
    scan.add_argument("--root", required=True, type=Path)
    scan.add_argument("--scope", choices=("track", "album", "folder"), required=True)
    scan.add_argument("--selection", required=True)
    scan.add_argument("--plan", required=True, type=Path)
    write = commands.add_parser("write-copy")
    write.add_argument("--plan", required=True, type=Path)
    write.add_argument("--confirm", required=True)
    write.add_argument("--output", required=True, type=Path)
    write.add_argument("--decoder", required=True)
    scan.add_argument("--mpd-socket", type=Path, help="Optional MPD using the scan root as its music directory")
    write.add_argument("--mpd-socket", type=Path)
    write.add_argument("--mpd-root", type=Path)
    for command in (scan, write):
        command.add_argument("--scanner", required=True)
    args = cli.parse_args()
    if args.command == "write-copy" and (args.mpd_root is None) != (args.mpd_socket is None):
        cli.error("Use both --mpd-root and --mpd-socket")
    try:
        (preview if args.command == "analyze" else apply)(args)
    except KeyboardInterrupt:
        print("中断しました", file=sys.stderr)
        return 130
    except (ValueError, OSError, RuntimeError, KeyError) as exc:
        print(f"ReplayGain: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
