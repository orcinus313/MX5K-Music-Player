"""Drive the packaged player from its launch script. Runs inside the build container (see run.sh)."""
import array
import http.client
import math
import os
from pathlib import Path
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time
import urllib.parse
import zipfile

WORK = Path("/work")
PORTS = WORK / "roms/ports"
PORT = PORTS / "mx5kplayer"
MUSIC = WORK / "roms/music"
CONF = PORT / "conf"
PAD = WORK / "pad"
XDG = WORK / "xdg"
ROOT = WORK / "root"  # Stands before /sys and /dev for the player.
LIGHT = ROOT / "sys/class/backlight/panel/bl_power"
JACK = ROOT / "sys/class/extcon/extcon0/cable.0"
RATE = 48000


def run(*args, **kw):
    return subprocess.run([str(a) for a in args], check=True, **kw)


def passed(label):
    print("PASS", label, flush=True)


def wait_for(check, label, timeout=30):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = check()
        if value:
            return value
        time.sleep(0.05)
    raise AssertionError(f"timed out: {label}; {state()}")


def tone(uri, frequency, *codec, seconds=20, title=None, album="試験", artist="試験の音", track=None, art=None, tags=(), rate=44100, channels=2):
    path = MUSIC / uri
    path.parent.mkdir(parents=True, exist_ok=True)
    cover = ["-i", art, "-map", "0:a", "-map", "1:v", "-c:v", "copy", "-disposition:v", "attached_pic"] if art else []
    extra = [f"title={title or path.stem}", f"artist={artist}", f"album={album}", *([f"track={track}"] if track else []), *tags]
    # The source has a peak of 1/8.
    run("ffmpeg", "-nostdin", "-y", "-v", "error", "-f", "lavfi", "-i", f"sine=frequency={frequency}:sample_rate={rate}:duration={seconds}",
        *cover, *(["-af", "pan=stereo|c0=c0|c1=c0"] if channels == 2 else []), *(codec or ("-c:a", "flac")), *[x for tag in extra for x in ("-metadata", tag)], path)


def install(settings="language=ja\nscreen-off=0\n"):
    PORTS.mkdir(parents=True)
    with zipfile.ZipFile("/port.zip") as archive:
        assert {name.split("/")[0] for name in archive.namelist()} == {"MX5K Player.sh", "mx5kplayer"}
        archive.extractall(PORTS)
    master = WORK / "share/PortMaster"
    master.mkdir(parents=True)
    # What control.txt of PortMaster gives to the script.
    (master / "control.txt").write_text(
        'directory="work/roms"\nCFW_NAME="Test"\nDEVICE_ARCH="aarch64"\nESUDO=""\nGPTOKEYB2="true"\n'
        'get_controls() { sdl_controllerconfig=""; }\npm_platform_helper() { :; }\npm_finish() { echo FINISHED; }\n')
    run("aarch64-linux-gnu-g++-9", "-std=c++17", "-shared", "-fPIC", "-O1", "-I/usr/include/SDL2",
        "-I/usr/include/aarch64-linux-gnu/SDL2", "/tests/pad.cpp", "-o", WORK / "pad.so", "-lSDL2", "-ldl", "-static-libstdc++")
    os.mkfifo(PAD)
    binary = PORT / "mx5kplayer.aarch64"
    binary.rename(PORT / "real")
    (PORT / "real").chmod(0o755)
    binary.write_text(f'#!/bin/sh\nexec qemu-aarch64-static -E LD_PRELOAD={WORK}/pad.so -E TEST_PAD={PAD} ./real "$@"\n')
    CONF.mkdir()
    if settings:
        (CONF / "settings").write_text(settings)
    LIGHT.parent.mkdir(parents=True)
    LIGHT.write_text("0\n")
    (XDG / "pulse").mkdir(parents=True)
    XDG.chmod(0o700)
    os.makedirs(os.environ["HOME"], exist_ok=True)
    os.environ.update(XDG_RUNTIME_DIR=str(XDG), XDG_DATA_HOME=str(WORK / "share"), DISPLAY=":99", SDL_VIDEODRIVER="x11",
                      SDL_AUDIODRIVER="pulseaudio", PULSE_SERVER=f"unix:{XDG}/pulse/native", MX5KPLAYER_TRACE="1",
                      MX5KPLAYER_TEST_ROOT=str(ROOT))


def sound_server():
    server = subprocess.Popen(["pulseaudio", "-n", "--exit-idle-time=-1", "--use-pid-file=no", "--disable-shm=yes",
                               "-L", f"module-null-sink sink_name=test rate={RATE}",
                               "-L", f"module-native-protocol-unix auth-anonymous=1 socket={XDG}/pulse/native"], stderr=subprocess.DEVNULL)
    wait_for(lambda: subprocess.run(["pactl", "info"], capture_output=True).returncode == 0, "sound server")
    return server


def screen(size="640x480"):
    subprocess.Popen(["Xvfb", ":99", "-screen", "0", size + "x24", "-noreset"], stderr=subprocess.DEVNULL)
    wait_for(lambda: subprocess.run(["xdotool", "getmouselocation"], capture_output=True).returncode == 0, "screen")


def log():
    try:
        return (PORT / "log.txt").read_text(errors="replace")
    except FileNotFoundError:
        return ""


def state():
    """What the player told last: word, place, size, seconds, shuffle, repeat, volume, uri."""
    rows = re.findall(r"^STATE (\w+) song=(\d+)/(\d+) ms=(\d+) shuffle=(\d) repeat=(\d) volume=(-?\d+) uri=(.*)$", log(), re.M)
    if not rows:
        return None
    word, place, size, ms, *numbers, uri = rows[-1]
    return dict(word=word, place=int(place), size=int(size), at=int(ms) // 1000, shuffle=int(numbers[0]), repeat=int(numbers[1]),
                volume=int(numbers[2]), uri=uri)


def is_now(**wanted):
    now = state() or {}
    return all(now.get(key) == value for key, value in wanted.items())


def until(label="", timeout=30, **wanted):
    wait_for(lambda: is_now(**wanted), f"{label} {wanted}", timeout)


def launch():
    (PORT / "log.txt").unlink(missing_ok=True)
    process = subprocess.Popen(["bash", str(PORTS / "MX5K Player.sh")], start_new_session=True, stdout=subprocess.DEVNULL)
    wait_for(lambda: re.search(r"^Library: \d+ songs", log(), re.M) and state(), "library")
    window = wait_for(lambda: subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "MX5K"], capture_output=True,
                                             text=True).stdout.split(), "window")
    run("xdotool", "windowfocus", "--sync", window[-1])
    time.sleep(1)
    return process


def quit_player(process):
    pad("+back", "+start", "-start", "-back")
    process.wait(20)
    wait_for(lambda: "FINISHED" in log(), "the end of the launch script", 5)  # Its log is written by another process.


def pad(*lines, wait=0.25):
    fifo = os.open(PAD, os.O_WRONLY | os.O_NONBLOCK)  # Fails when the player has gone.
    os.write(fifo, "".join(line + "\n" for line in lines).encode())
    os.close(fifo)
    time.sleep(wait)


def press(*names):
    for name in names:
        pad("+" + name, "-" + name)


def record(seconds):
    with subprocess.Popen(["parec", "-d", "test.monitor", "--format=s16le", f"--rate={RATE}", "--channels=2", "--latency-msec=30"],
                          stdout=subprocess.PIPE) as recorder:
        data = array.array("h", recorder.stdout.read(int(RATE * seconds) * 4))
        recorder.terminate()
    return data[0::2], data[1::2]


def heard(seconds=0.4):
    """Peak and frequency of the left channel."""
    left, _ = record(seconds)
    crossings = [i for i in range(1, len(left)) if left[i - 1] < 0 <= left[i]]
    peak = max(map(abs, left))
    return peak, (len(crossings) - 1) * RATE / (crossings[-1] - crossings[0]) if peak > 20 and len(crossings) > 2 else 0


def sounds(frequency, label="", timeout=15):
    wait_for(lambda: abs(heard()[1] - frequency) < 3, f"{label} {frequency} Hz", timeout)


def shot(name):
    run("import", "-window", "root", WORK / f"{name}.png")


def page(times=1):
    press(*["rightshoulder"] * times)


def open_category(row):
    """From Now Playing to a list in Library. Its rows: 0 recent, 1 all, 2 albums ... 8 playlists, 9 favorites."""
    page()
    press("b", "b", "b", *["dpup"] * 10, *["dpdown"] * row, "a")


def play_all_songs_row(row):
    open_category(1)
    press(*["dpdown"] * row, "a")


def sound():
    """Every format, its loudness and its tags; no gap between songs; seeking, volume, ReplayGain."""
    formats = {"a.flac": ["-c:a", "flac"], "b.mp3": ["-c:a", "libmp3lame"], "c.ogg": ["-c:a", "libvorbis"], "d.opus": ["-c:a", "libopus"],
               "e.m4a": ["-c:a", "aac"], "f.aac": ["-c:a", "aac"], "g.m4a": ["-c:a", "alac"], "h.wav": ["-c:a", "pcm_s16le"],
               "i.aiff": ["-c:a", "pcm_s16be"], "j.flac": ["-c:a", "flac", "-sample_fmt", "s32"]}
    for i, (name, codec) in enumerate(formats.items(), 1):
        rate = 96000 if name == "j.flac" else 48000 if name == "d.opus" else 44100
        tone(f"形式/{name}", 300 + 40 * i, *codec, track=i, rate=rate, seconds=6, channels=1 if name == "h.wav" else 2)
    # One tone cut in two at a place where a gap of even one sample is seen.
    run("ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i", "sine=frequency=441:sample_rate=48000:duration=16", "-af", "pan=stereo|c0=c0|c1=c0", WORK / "whole.wav")
    (MUSIC / "続き").mkdir()
    for i, (start, end) in enumerate(((0, 300017), (300017, 768000)), 1):
        run("ffmpeg", "-nostdin", "-v", "error", "-i", WORK / "whole.wav", "-af", f"atrim=start_sample={start}:end_sample={end}",
            "-metadata", f"title=続き{i}", "-metadata", "album=続き", "-metadata", f"track={i}", MUSIC / f"続き/{i}.flac")
    tone("音量/gain.flac", 500, tags=("REPLAYGAIN_TRACK_GAIN=-6.02 dB", "REPLAYGAIN_ALBUM_GAIN=+6.02 dB", "REPLAYGAIN_ALBUM_PEAK=0.125"), seconds=60)
    process = launch()
    assert f"Library: {len(formats) + 3} songs" in log() and "Music folder: /work/roms/music (automatic)" in log(), log()
    # Folders: 形式, 続き, 音量 in the order of their characters.
    open_category(6)
    shot("01-folders")
    press("a", "a")
    for i, name in enumerate(formats, 1):
        until(word="play", uri=f"形式/{name}", place=i)
        time.sleep(0.3)  # AAC without a container begins with a moment of near silence.
        peak, frequency = heard(0.5)
        assert abs(frequency - (300 + 40 * i)) < 3 and abs(peak - 4096) < 450, (name, peak, frequency)
    passed("all formats play in turn, with the right pitch and loudness")
    until(word="stop")
    assert heard()[0] == 0
    passed("stops at the end")

    press("rightshoulder", "b", "dpdown", "a", "a")
    until(word="play", uri="続き/1.flac")
    left, right = record(8)
    until(uri="続き/2.flac")
    first = next(i for i, x in enumerate(left) if abs(x) > 3000)
    body = left[first:]
    # A tone obeys x[n+1] = 2 cos(w) x[n] - x[n-1]; any gap or click breaks that.
    factor = 2 * math.cos(2 * math.pi * 441 / RATE)
    worst = max(abs(body[i + 1] - factor * body[i] + body[i - 1]) for i in range(1, len(body) - 1))
    assert worst < 12 and max(map(abs, body)) in range(4090, 4100) and left == right, (worst, max(map(abs, body)))
    passed(f"no gap between songs (largest error {worst:.1f} of 32768)")

    # The position is the first control: up, then left and right in steps of five seconds.
    press("dpup", "dpright", "a")
    wait_for(lambda: state()["at"] >= 5, "seek")
    press("start")
    until(word="pause")
    at = state()["at"]
    assert heard()[0] == 0
    press("dpleft", "a")
    wait_for(lambda: state()["at"] < at, "seek while paused")
    time.sleep(1)
    assert state()["word"] == "pause" and heard()[0] == 0
    press("start")
    sounds(441, "after the pause")
    passed("seek and pause")

    press("rightshoulder", "b", "dpdown", "a", "a")
    until(word="play", uri="音量/gain.flac")
    sounds(500)
    assert abs(heard()[0] - 4096) < 20
    page(3)
    press("dpdown", "a", "dpdown", "a")
    time.sleep(0.5)
    assert abs(heard()[0] - 2048) < 20, heard()
    press("a", "dpdown", "a")
    time.sleep(0.5)
    assert abs(heard()[0] - 8192) < 40, heard()
    press("a", "dpup", "dpup", "a")
    time.sleep(0.5)
    assert abs(heard()[0] - 4096) < 20, heard()
    passed("ReplayGain off, track and album")
    press("dpdown", *["dpleft"] * 6)
    until(volume=-6)
    assert abs(heard()[0] - 4096 * 10 ** (-6 / 20)) < 20, heard()
    press(*["dpright"] * 8)
    until(volume=0)
    shot("02-settings")
    passed("volume of the player")
    quit_player(process)


def first():
    """Without any settings yet: English. The search begins with letters in both languages."""
    tone("一/x.flac", 440, title="Alpha", artist="z", album="z")
    tone("一/y.flac", 550, title="あさ", artist="z", album="z")
    process = launch()
    assert not (CONF / "settings").exists()

    def find_first_key(name):
        open_category(7)
        time.sleep(0.3)
        shot(f"{name}-keyboard")
        press("a", "start")
        time.sleep(0.5)
        shot(f"{name}-found")
        press("a")
    find_first_key("01-english")
    until(word="play", size=1, uri="一/x.flac")
    passed("the first key of the search is A")

    page(3)
    press(*["dpdown"] * 3, "a")
    wait_for(lambda: "swap-ab=1" in (CONF / "settings").read_text() if (CONF / "settings").exists() else False, "swapped")
    assert "language=en" in (CONF / "settings").read_text()
    shot("02-settings")
    passed("English at first")
    press("b", "dpdown", "a")
    wait_for(lambda: "swap-ab=0\nlanguage=ja" in (CONF / "settings").read_text(), "Japanese")
    quit_player(process)
    process = launch()
    press("righttrigger")
    until(word="stop")
    find_first_key("03-japanese")
    until(word="play", size=1, uri="一/x.flac")
    passed("and also in Japanese")
    quit_player(process)


def keys():
    """The places of the keys for hiragana, katakana, letters and signs, and the ways between them."""
    for i in range(2):
        tone(f"一/{i}.flac", 440, seconds=100, track=i + 1)
    process = launch()
    play_all_songs_row(0)
    until(word="play")
    page(2)

    def save(name, *buttons):
        press("y", *["dpdown"] * 12, "a")
        time.sleep(0.3)
        press(*buttons, "start")
        wait_for((CONF / f"playlists/{name}.m3u").exists, name)
    press("y", *["dpdown"] * 12, "a")
    for name in ("1-hiragana", "2-katakana", "3-letters", "4-signs"):
        time.sleep(0.3)
        shot(name)
        press("y")
    press("b")
    # Right along the first line to the space, down over delete and enter, over the gap, and to the last line.
    save("ヴぉろ", *["dpright"] * 10, *["dpdown"] * 3, "a", "dpdown", "a", *["dpup"] * 4, "dpleft", "a")
    # Along the last column: two characters, and the second one goes again.
    save("らわ", *["dpright"] * 5, "a", "dpdown", "a", "a", *["dpright"] * 5, "a")
    save("ャ", "y", *["dpdown"] * 7, *["dpright"] * 3, "a")
    passed("hiragana and katakana are in lines of two groups")
    # 0 is at the left. Nothing is below 9, so the last key there comes, and two to the left is delete.
    save("09", "y", "y", *["dpdown"] * 5, "a", *["dpright"] * 9, "a", "a", "dpdown", "dpleft", "dpleft", "a")
    # Above 9 there is a gap, and above that a letter.
    save("9t", "y", "y", *["dpdown"] * 5, *["dpright"] * 9, "a", "dpup", "a")
    passed("the digits begin at the left, and gaps are skipped")
    open_category(7)
    time.sleep(0.3)
    shot("5-search")
    quit_player(process)


def queue():
    """What the queue does with albums, shuffle, repeat, playlists, missing and broken songs, and a restart."""
    for i, name in enumerate("dcba", 1):
        tone(f"盤/{name}.flac", 300 + 50 * i, track=i, seconds=3, title=name)
    for i in range(6):
        tone(f"長/{i}.flac", 600 + 50 * i, track=i + 1, seconds=40, title=f"z{i}")
    (MUSIC / "壊").mkdir()
    (MUSIC / "壊/1.flac").write_bytes(b"no song")
    tone("壊/2.flac", 1000, seconds=30, track=2)
    process = launch()

    # Folders in order: 壊 盤 長
    open_category(6)
    press("dpdown", "a", "dpdown", "a")
    seen = []

    def watch():
        now = state()
        if now["word"] == "play" and (not seen or seen[-1] != now["place"]):
            seen.append(now["place"])
        return now["word"] == "stop"
    until(word="play")
    wait_for(watch, "end of the album")
    assert seen == [2, 3, 4], seen
    press("start")
    until(word="play", place=1, uri="盤/d.flac")
    passed("an album plays from the chosen song to its end, and START begins it again")

    page()
    press("b", "dpdown", "a", "dpdown", "a")
    until(word="play", place=2, size=6, uri="長/1.flac")
    press("lefttrigger")
    until(place=1)
    press("righttrigger", "righttrigger")
    until(place=3)
    time.sleep(4)
    press("lefttrigger")
    wait_for(lambda: state()["at"] < 3 and state()["place"] == 3, "L2 starts the song again")
    passed("previous, next, and the same song again")

    # Now Playing: play is chosen; to the right are next, shuffle, repeat.
    press("dpright", "dpright", "a")
    until(shuffle=1, uri="長/2.flac")
    order = [state()["uri"]]
    for _ in range(5):
        press("righttrigger")
        wait_for(lambda: state()["uri"] != order[-1] and state()["word"] == "play", "next in shuffle")
        order.append(state()["uri"])
    assert sorted(order) == [f"長/{i}.flac" for i in range(6)], order
    press("righttrigger")
    until(word="stop")
    press("start", "dpright", "a")
    until(word="play", repeat=1)
    for _ in range(7):
        press("righttrigger")
    assert state()["word"] == "play"
    press("a")
    until(repeat=2)
    press("a", "dpleft", "a")
    until(repeat=0, shuffle=0)
    passed("shuffle plays each song once; repeat goes round")

    page(2)
    press(*["dpup"] * 6, "a")
    until(place=1, uri="長/0.flac")
    pad("+y", "+dpdown", "-dpdown", "+dpdown", "-dpdown", "-y")
    until(place=3, uri="長/0.flac")
    press("y", "dpdown", "dpdown", "dpdown", "a", "dpdown", "a")
    until(size=5, uri="長/3.flac")
    passed("songs are moved and removed")

    # Save the queue as a playlist: the last row of the menu, then a name from the keyboard.
    press("y", *["dpdown"] * 7, "a", "a", "dpright", "a", "start")
    wait_for((CONF / "playlists/あい.m3u").exists, "playlist file")
    assert (CONF / "playlists/あい.m3u").read_text().split() == [f"長/{i}.flac" for i in (1, 2, 3, 4, 5)]
    page(3)
    press("b", "b", *["dpup"] * 10, *["dpdown"] * 8, "a", "a")
    time.sleep(0.5)
    shot("01-playlist")
    press("dpdown", "a")
    until(size=10, place=7, uri="長/2.flac")
    passed("a playlist is saved, opened and played")

    # The position survives, also when the player is killed.
    time.sleep(3)
    pad("+back", wait=0.5)
    at = state()["at"]
    run("pkill", "-9", "-f", "./real")
    process.wait(10)
    (MUSIC / "長/5.flac").unlink()
    process = launch()
    until(word="pause", uri="長/2.flac")
    wait_for(lambda: state()["size"] == 8, "a missing song leaves the queue")
    assert abs(state()["at"] - at) <= 1, (state(), at)
    press("start")
    sounds(700)
    assert state()["at"] >= at
    passed("a killed player goes on where it was")

    page()
    press("b", "b", *["dpup"] * 10, *["dpdown"] * 6, "a", "a", "a")
    until(word="play", uri="壊/2.flac")
    sounds(1000)
    shot("02-skipped")
    passed("a broken song is skipped")

    # Deleted while it plays: the question has "cancel" first.
    pad("+x", wait=3.5)
    pad("-x")
    press("dpdown", "a")
    wait_for(lambda: not (MUSIC / "壊/2.flac").exists(), "deleted file")
    passed("a song is deleted after the question")
    quit_player(process)

    process = launch()
    run("pkill", "-TERM", "-f", "./real")
    process.wait(15)
    assert "FINISHED" in log()
    passed("SIGTERM ends the player")


def tags():
    """Songs without tags, and with tags of old programs, which are not in UTF-8."""
    folder = MUSIC / "一"
    size = lambda n: n.to_bytes(4, "little")
    bare = ("title=", "artist=", "album=")

    def wave(name, **info):
        tone(f"一/{name}.wav", 440, "-fflags", "+bitexact", seconds=8, tags=bare)
        path = folder / f"{name}.wav"
        rows = b"INFO" + b"".join(key.encode() + size(len(text) + 1) + text + b"\0" * (2 - len(text) % 2) for key, text in info.items())
        body = path.read_bytes()[8:] + (b"LIST" + size(len(rows)) + rows if info else b"")
        path.write_bytes(b"RIFF" + size(len(body)) + body)

    def mp3(name, title, artist, old=False):
        tone(f"一/{name}.mp3", 440, "-id3v2_version", "0", "-write_xing", "0", seconds=8, tags=bare)
        path = folder / f"{name}.mp3"
        if old:  # ID3v1 at the end: 30 bytes for each.
            path.write_bytes(path.read_bytes() + b"TAG" + title[:30].ljust(30, b"\0") + artist[:30].ljust(30, b"\0") + bytes(64) + b"\xff")
            return
        frames = b"".join(key + (len(text) + 1).to_bytes(4, "big") + b"\0\0\0" + text for key, text in ((b"TIT2", title), (b"TPE1", artist)))
        path.write_bytes(b"ID3\3\0\0" + bytes(len(frames) >> shift & 127 for shift in (21, 14, 7, 0)) + frames + path.read_bytes())

    sjis = lambda text: text.encode("cp932")
    wave("01 タグなし")
    wave("02", INAM="曲名".encode(), IART="歌手".encode())
    wave("03", INAM=sjis("曲名ソ表示ABC①"), IART=sjis("ﾃｽﾄ歌手"), IPRD=sjis("弾"))
    wave("04", INAM="Édith don’t".encode("cp1252"), IART="Motörhead".encode("cp1252"))
    mp3("05", sjis("夜空の曲"), sjis("髙橋"))
    mp3("06", "Don’t “Stop”".encode("cp1252"), "Beyoncé".encode("cp1252"))
    mp3("07", sjis("a" + "長い曲名" * 5), sjis("歌手"), old=True)  # Cut off within a character.
    mp3("08", ("長い曲名" * 5).encode()[:29], "歌手".encode(), old=True)
    wanted = {"01 タグなし.wav": ("01 タグなし.wav", ""), "02.wav": ("曲名", "歌手"), "03.wav": ("曲名ソ表示ABC①", "ﾃｽﾄ歌手"),
              "04.wav": ("Édith don’t", "Motörhead"), "05.mp3": ("夜空の曲", "髙橋"), "06.mp3": ("Don’t “Stop”", "Beyoncé"),
              "07.mp3": ("a" + ("長い曲名" * 5)[:14], "歌手"), "08.mp3": (("長い曲名" * 5)[:9], "歌手")}
    table = PORT / "conf/library.tsv"

    def rows():
        found = [row.split("\t") for row in table.read_text().splitlines()[1:]]
        return {row[0].split("/")[1]: row for row in found}
    process = launch()
    wait_for(lambda: "Library: 8 songs" in log(), "library")
    got = {name: (row[1], row[2]) for name, row in rows().items()}
    assert got == wanted, "\n".join(f"{name}: {got.get(name)} instead of {wanted[name]}" for name in wanted if got.get(name) != wanted[name])
    assert rows()["03.wav"][3] == "弾"
    passed("titles without tags, in UTF-8, Shift_JIS and Western encodings")
    for row in range(8):
        play_all_songs_row(row)
        sounds(440, f"row {row}")
    passed("they all play")
    open_category(1)
    time.sleep(1)
    shot("tags")
    quit_player(process)

    # What an earlier version kept: the bytes of the file. The day it was added stays.
    lines = table.read_bytes().split(b"\n")
    for i, line in enumerate(lines):
        cells = line.split(b"\t")
        if len(cells) == 17:
            cells[16] = b"1700000000"
            if cells[0].endswith(b"03.wav"): cells[1] = sjis("曲名ソ").replace(b"\\", b"\\\\")  # As the player writes it.
            if cells[0].endswith(b"02.wav"): cells[1] = "そのまま".encode()  # Not read again, for the file is the same.
            lines[i] = b"\t".join(cells)
    table.write_bytes(b"\n".join(lines))
    process = launch()
    wait_for(lambda: b"\xe3\x82\xbd\xe8\xa1\xa8" in table.read_bytes(), "read again")
    assert rows()["03.wav"][1] == wanted["03.wav"][0] and rows()["02.wav"][1] == "そのまま", rows()
    assert all(row[16] == "1700000000" for row in rows().values()), rows()
    passed("titles kept by an earlier version are put right")
    quit_player(process)


def places():
    """The volume of the device on Now Playing, and the places that Settings offers for music."""
    tone("一/a.flac", 440, seconds=200)
    tools = WORK / "tools"
    tools.mkdir()
    level, asked = WORK / "level", WORK / "asked"
    level.write_text("Volume: 0.45\n")
    (tools / "wpctl").write_text(f'#!/bin/sh\necho "$@" >> {asked}\ncat {level}\n')
    (tools / "wpctl").chmod(0o755)
    os.environ["PATH"] = f"{tools}:{os.environ['PATH']}"
    # As on MustardOS: the card at /work/card, and folders of it at other places again.
    card = WORK / "card one"
    for name in ("ROMS", "MUOS/save", "MUOS/bios"):
        (card / name).mkdir(parents=True)
    second = [WORK / f"storage/{i}" for i in range(12)]
    other, lone = WORK / "sdcard", WORK / "lone"
    for folder in (*second, other, lone):
        folder.mkdir(parents=True)
    rows = ["22 1 179:5 / / rw - ext4 /dev/root rw", f"30 22 179:1 / {str(card).replace(' ', chr(92) + '040')} rw,noatime shared:1 - exfat /dev/a rw",
            f"31 22 179:33 / {other} rw - vfat /dev/b rw", f"32 22 179:40 /inside {lone} rw - ext4 /dev/c rw",
            *[f"{40 + i} 22 {'179:1' if i % 2 else '179:5'} /MUOS/{i} {folder} rw shared:1 master:2 - {'exfat /dev/a' if i % 2 else 'ext4 /dev/root'} rw"
              for i, folder in enumerate(second)], f"60 22 0:5 / {WORK}/memory rw - tmpfs tmpfs rw"]
    (ROOT / "proc/self").mkdir(parents=True)
    (ROOT / "proc/self/mountinfo").write_text("\n".join(rows) + "\n")

    process = launch()
    wait_for(lambda: "Volume of the system: wpctl" in log(), "volume of the system")
    time.sleep(1)
    shot("volume-45")
    level.write_text("Volume: 0.50 [MUTED]\n")
    time.sleep(3.5)
    shot("volume-muted")
    assert (WORK / "volume-45.png").read_bytes() != (WORK / "volume-muted.png").read_bytes()
    count = lambda: len(asked.read_text().splitlines())
    page(1)
    time.sleep(2)
    before = count()
    time.sleep(4)
    assert count() == before, "asked although it is not on the screen"
    page(3)
    wait_for(lambda: count() > before, "asked again", 3)
    pad("+back", wait=1.5)
    pad("-back")
    wait_for(lambda: "DARK" in log(), "dark")
    time.sleep(1)
    before = count()
    time.sleep(4)
    assert count() == before, "asked in the dark"
    press("start")
    wait_for(lambda: "LIT" in log().split("DARK")[-1], "lit")
    passed("the volume of the device, asked for only while it is shown")

    page(3)
    press(*["dpup"] * 12, *["dpdown"] * 8, "a")
    wait_for(lambda: "Places for music:" in log(), "places")
    found = re.findall(r"\[([^\]]*)\]", re.search(r"Places for music:(.*)", log())[1])
    assert found == [str(WORK / "roms"), str(WORK), str(card), str(other), str(lone)], found
    time.sleep(0.5)
    shot("places")
    passed("each card once, without the folders that the system shows twice")
    quit_player(process)


def boost():
    """What plumOS adds to the sound is taken back, but not for a USB sound card, to which it adds nothing."""
    tone("一/a.flac", 440, seconds=200)
    volume, saved = ROOT / "run/plumos/volume", ROOT / "mnt/plumos/config/system"
    volume.mkdir(parents=True)
    saved.mkdir(parents=True)
    (volume / "current").write_text("6\n")

    def loud(decibels):
        wanted = 4096 * 10 ** (decibels / 20)
        wait_for(lambda: abs(heard()[0] - wanted) < max(12, wanted / 50), f"{decibels} dB", 8)
    process = launch()  # An older version, without a file for it.
    play_all_songs_row(0)
    sounds(440)
    loud(0)
    assert "Boost of" not in log(), log()
    (saved / "speaker-boost-step").write_text("20\n")
    loud(-10)
    (volume / "speaker-boost-step").write_text("30\n")
    loud(-15)
    page(3)
    press("dpdown", "dpdown", *["dpleft"] * 6)
    until(volume=-6)
    loud(-21)
    card = ROOT / "proc/asound/card1"
    (card / "pcm0p").mkdir(parents=True)
    (card / "usbid").write_text("1234:5678\n")
    loud(-6)
    (card / "usbid").unlink()
    loud(-21)
    passed("what the system adds is taken back, except for USB")
    quit_player(process)
    assert "volume -6\n" in (CONF / "state").read_text()
    process = launch()
    recorded = []
    recorder = threading.Thread(target=lambda: recorded.append(record(3)[0]))
    recorder.start()
    press("start")
    recorder.join()
    assert 300 < max(map(abs, recorded[0])) < 4096 * 10 ** (-20 / 20), max(map(abs, recorded[0]))
    passed("from the first moment on")
    quit_player(process)


def themes():
    """The colors chosen in Settings, on every kind of page, and kept for the next start."""
    for i in range(4):
        tone(f"一/{i}.flac", 440 + 110 * i, seconds=200, track=i + 1)
    grounds = {"red": "#000000", "sakura": "#FEF8FA", "blue": "#0C1118", "standard": "#0C1118"}
    settings = CONF / "settings"
    ground = lambda name: subprocess.run(["convert", WORK / f"{name}.png", "-format", "%[pixel:p{1,1}]", "info:"], capture_output=True, text=True).stdout
    process = launch()
    play_all_songs_row(1)
    sounds(550)
    pad("+y", wait=1)  # A favorite, for the heart.
    pad("-y")
    for name, color in grounds.items():
        page(3)
        press(*["dpup"] * 12, *["dpdown"] * 5, "a")
        wait_for(lambda: f"theme={name}\n" in settings.read_text(), name)
        time.sleep(0.5)
        shot(f"{name}-1-settings")
        press("rightshoulder")
        time.sleep(0.5)
        shot(f"{name}-2-playing")
        press("x")
        time.sleep(0.5)
        shot(f"{name}-3-info")
        press("rightshoulder")
        shot(f"{name}-6-data")
        press("b", "rightshoulder", "b", "b", *["dpup"] * 10, "dpdown", "a")
        shot(f"{name}-4-songs")
        press("y")
        shot(f"{name}-5-menu")
        press("b", "b", "leftshoulder")
        for picture in ("1-settings", "2-playing", "4-songs", "5-menu"):
            found = ground(f"{name}-{picture}")
            wanted = subprocess.run(["convert", f"xc:{color}", "-format", "%[pixel:p{0,0}]", "info:"], capture_output=True, text=True).stdout
            assert re.findall(r"\d+", found)[:3] == re.findall(r"\d+", wanted)[:3], (name, picture, found, wanted)
    passed("four themes")
    page(3)
    press(*["dpup"] * 12, *["dpdown"] * 5, "a", "a")
    wait_for(lambda: "theme=sakura\n" in settings.read_text(), "sakura")
    quit_player(process)
    process = launch()
    shot("kept")
    assert "FEF8FA" in subprocess.run(["convert", WORK / "kept.png", "-crop", "1x1+1+1", "txt:"], capture_output=True, text=True).stdout.upper()
    passed("the theme is kept")
    quit_player(process)


def levels():
    """The speaker and the headphones each have their own volume of the player."""
    tone("一/a.flac", 440, seconds=200)
    JACK.mkdir(parents=True)
    (JACK / "name").write_text("HEADPHONE\n")
    (JACK / "state").write_text("0\n")
    process = launch()
    play_all_songs_row(0)
    sounds(440)
    full = heard()[0]

    def loud(decibels):
        wanted = full * 10 ** (decibels / 20)
        wait_for(lambda: abs(heard()[0] - wanted) < max(20, wanted / 20), f"{decibels} dB", 8)
    page(3)
    press("dpdown", "dpdown", *["dpleft"] * 6)
    until(volume=-6)
    loud(-6)
    (JACK / "state").write_text("1\n")
    until(volume=0, timeout=3)
    loud(0)
    press(*["dpleft"] * 20)
    until(volume=-20)
    loud(-20)
    shot("headphones")
    (JACK / "state").write_text("0\n")
    until(word="pause", volume=-6, timeout=3)
    press("start")
    until(word="play")
    loud(-6)
    shot("speaker")
    # Never as loud as the speaker for a moment when they are put in.
    taken = []
    recorder = threading.Thread(target=lambda: taken.append(record(4)[0]))
    recorder.start()
    time.sleep(1)
    (JACK / "state").write_text("1\n")
    recorder.join()
    size = RATE // 50
    peaks = [max(map(abs, taken[0][i:i + size])) for i in range(0, len(taken[0]) - size, size)]
    silent = [i for i, peak in enumerate(peaks) if peak < 20 and i > 10]
    assert silent and max(peaks[silent[0]:]) < full * 0.12, peaks
    passed("speaker and headphones each have their own volume")
    quit_player(process)
    kept = (CONF / "state").read_text()
    assert "volume -6\n" in kept and "headphones -20\n" in kept, kept
    process = launch()
    until(volume=-20)
    quit_player(process)
    # As an earlier version left it: one volume for both.
    (CONF / "state").write_text(kept.replace("headphones -20\n", ""))
    process = launch()
    until(volume=-6)
    passed("they are kept, and the one of an earlier version counts for both")
    quit_player(process)


def device():
    """Screen off, headphones, buttons, a sound server that dies, no music folder."""
    tone("一/a.flac", 440, seconds=200)
    JACK.mkdir(parents=True)
    (JACK / "name").write_text("HEADPHONE\n")
    (JACK / "state").write_text("1\n")
    process = launch()
    play_all_songs_row(0)
    sounds(440)

    def lit():
        return LIGHT.read_text().strip() == "0"
    pad("+back", wait=0.7)
    assert "DARK" not in log(), "not before 0.8 seconds"
    wait_for(lambda: "DARK" in log(), "black while SELECT is held", 3)
    time.sleep(0.3)
    assert lit() and log().rstrip().count("DARK") == 1, "black while SELECT is held, but the backlight stays"
    pad("-back")
    wait_for(lambda: not lit(), "backlight off")
    assert heard()[1] > 400
    # Locked: L2 and R2 work in the dark, and nothing but SELECT and START lights the screen.
    before = state()
    press("a", "b", "x", "y", "dpup", "dpdown", "dpleft", "dpright", "leftshoulder", "rightshoulder")
    pad("+x", wait=3.3)
    pad("-x")
    assert not lit() and state()["word"] == "play" and state()["at"] >= before["at"], state()
    wait_for(lambda: state()["at"] >= 6, "far enough to go back")
    press("lefttrigger")
    wait_for(lambda: state()["at"] < 4, "from the beginning again", 5)
    assert not lit() and log().count("LIT") == 0 and state()["word"] == "play"
    press("start")
    wait_for(lit, "START lights it", 5)
    assert state()["word"] == "play", "and does nothing else"
    pad("+back", wait=1.2)
    pad("-back")
    wait_for(lambda: not lit(), "dark and locked again")
    press("lefttrigger", "a")
    time.sleep(0.5)
    assert not lit()
    passed("SELECT locks the buttons, and L2/R2 work in the dark")
    begun = time.monotonic()
    press("back")
    wait_for(lit, "backlight on", 5)
    slowest = time.monotonic() - begun - 0.25
    assert state()["word"] == "play" and (WORK / "roms/music/一/a.flac").exists()
    press("start")
    until(word="pause")
    press("start")
    until(word="play")
    for _ in range(12):
        pad("+back", wait=1)
        pad("-back")
        wait_for(lambda: LIGHT.read_text().strip() == "4", "backlight off")
        begun = time.monotonic()
        pad("+back", "-back", wait=0)
        wait_for(lit, "backlight on")
        slowest = max(slowest, time.monotonic() - begun)
    passed(f"screen off and on; lit within {slowest * 1000:.0f} ms")
    # Held for hardly longer than the 0.8 seconds. QEMU takes 0.1 for a picture, before which nothing is noticed.
    for _ in range(25):
        pad("+back", wait=0.93)
        pad("-back")
        wait_for(lambda: LIGHT.read_text().strip() == "4", "backlight off after a short hold", 3)
        press("back")
        wait_for(lit, "backlight on")
    passed("a hold counts even when it has just been long enough")

    (JACK / "state").write_text("0\n")
    until(word="pause", timeout=3)
    time.sleep(0.5)
    shot("01-unplugged")
    (JACK / "state").write_text("1\n")
    time.sleep(1)
    assert state()["word"] == "pause"
    press("start")
    until(word="play")
    passed("pulling out the headphones pauses")

    # Put in while the speaker plays: silence at once, for a second, and the song goes on from there.
    (JACK / "state").write_text("0\n")
    until(word="pause", timeout=3)
    time.sleep(0.5)
    press("start")
    until(word="play")
    time.sleep(1)
    taken = []
    recorder = threading.Thread(target=lambda: taken.append(record(4)[0]))
    recorder.start()
    time.sleep(1)
    (JACK / "state").write_text("1\n")
    recorder.join()
    size = RATE // 50
    peaks = [max(map(abs, taken[0][i:i + size])) for i in range(0, len(taken[0]) - size, size)]
    quiet = "".join("-" if peak < 20 else "x" for peak in peaks)
    gap = max(re.findall("-+", quiet.strip("-")), key=len)
    assert 45 <= len(gap) <= 75, quiet
    after = peaks[quiet.index(gap) + len(gap):]
    assert after[1] < max(after) / 2, after[:30]
    assert state()["word"] == "play" and "silent for a moment" in log()
    passed(f"putting in the headphones: silent for {len(gap) * 0.02:.2f} s, then softly louder")

    # With A and B exchanged, B confirms.
    page(3)
    press("dpdown", "dpdown", "dpdown", "a")
    wait_for(lambda: "swap-ab=1" in (CONF / "settings").read_text(), "swapped")
    press("a")
    assert "swap-ab=1" in (CONF / "settings").read_text()
    press("dpdown", "b")
    wait_for(lambda: "language=en" in (CONF / "settings").read_text(), "English")
    shot("02-english")
    press("dpup", "b")
    wait_for(lambda: "swap-ab=0" in (CONF / "settings").read_text(), "not swapped")
    passed("buttons and language")

    # The sound server dies and comes back: the player opens the output again and goes on.
    print(*re.findall(r"^SLOW.*$", log(), re.M), sep="\n", end="\n" if "SLOW" in log() else "")
    before = state()["at"]
    os.kill(SERVER[0].pid, signal.SIGKILL)
    SERVER[0].wait()
    time.sleep(6)
    press("leftshoulder")
    SERVER[0] = sound_server()
    sounds(440, "after the sound server came back", 25)
    assert state()["at"] >= before
    passed("a dead output is opened again")
    quit_player(process)

    shutil.move(MUSIC, WORK / "elsewhere")
    process = launch()
    assert MUSIC.is_dir() and "Library: 0 songs" in log()
    shot("03-no-songs")
    passed("starts without any song")

    # Settings, the folder "elsewhere" of the place /work, "use this folder".
    page(3)
    press(*["dpdown"] * 8, "a")
    places = ["/work", "/work/roms"]
    press(*["dpdown"] * (1 + places.index("/work")), "a", "dpdown", "a", "a")
    wait_for(lambda: "Music folder: /work/elsewhere\n" in log() and "Library: 1 songs" in log(), "the chosen folder")
    time.sleep(1)
    run("xdotool", "windowfocus", "--sync", subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "MX5K"],
                                                         capture_output=True, text=True).stdout.split()[-1])
    time.sleep(1)
    play_all_songs_row(0)
    sounds(440)
    passed("another music folder is chosen")
    quit_player(process)


def sleep():
    """After a sleep the clock of the sound is set, as often as it takes, and the music goes on."""
    tone("一/a.flac", 440, seconds=120)
    process = launch()
    play_all_songs_row(0)
    sounds(440)
    speeds = lambda: [float(x) for x in re.findall(r"runs at ([\d.]+) %", log())]
    wait_for(lambda: len(speeds()) == 1, "the first measurement")
    before = state()["at"]
    pad("sleep")
    wait_for(lambda: "slept for 10.0 s" in log(), "sleep noticed", 3)
    wait_for(lambda: "loud blocks" in log(), "opened again", 3)
    loud = int(re.search(r"PAD (\d+) loud blocks", log())[1])
    assert loud <= 2, f"{loud} blocks were heard before the clock was set"
    wait_for(lambda: len(speeds()) == 2, "measured after the sleep")
    wait_for(lambda: len(speeds()) == 3, "measured after the repair")
    first, second, third = speeds()
    assert abs(first - 100) < 1 and abs(second - 108.3) < 1 and abs(third - 100) < 1, speeds()
    sounds(440, "after the sleep")
    now = state()
    assert now["word"] == "play" and before + 8 <= now["at"] <= before + 30, (before, now)
    time.sleep(6)
    assert len(speeds()) == 3 and log().count("44100 Hz") == 2
    passed(f"after a sleep the clock is set until it is right: {first}, {second}, {third} %")

    # A sleep that the clocks do not count, for it was broken off: everything stands still for a moment.
    chip = ROOT / "proc/asound/card0/pcm0p/sub0"
    chip.mkdir(parents=True)
    (chip / "status").write_text("state: RUNNING\nowner_pid   : 12\ndelay       : 512\nhw_ptr      : 1000\n")
    (chip / "hw_params").write_text("access: RW\nformat: S16_LE\nrate: 48000 (48000/1)\nperiod_size: 256\nbuffer_size: 768\n")
    count = len(speeds())
    pad("stall")
    wait_for(lambda: re.search(r"slept for 0.0 s, the output stood still for [12]", log()), "the break noticed", 5)
    wait_for(lambda: len(speeds()) > count, "measured after the break")
    assert abs(speeds()[-1] - 100) < 1, speeds()
    assert "Chip: card0/pcm0p RUNNING, 48000 Hz S16_LE, 256 of 768 frames, delay 512" in log(), log()[-900:]
    sounds(440, "after the break")
    passed("a sleep that was broken off")

    # Paused it stays paused, at the same place.
    press("start")
    until(word="pause")
    before = state()["at"]
    pad("sleep")
    count = len(speeds())
    wait_for(lambda: len(speeds()) >= count + 2, "measured while paused")
    assert state()["word"] == "pause" and state()["at"] == before and heard()[0] == 0
    press("start")
    sounds(440, "after a sleep while paused")
    assert before <= state()["at"] <= before + 5
    passed("a sleep while paused")

    # Stopped at the end of the queue there is nothing to go on with.
    press("dpup", *["dpright"] * 30, "a")
    until(word="stop")
    pad("sleep")
    time.sleep(3)
    assert state()["word"] == "stop" and heard()[0] == 0
    passed("a sleep while stopped")
    quit_player(process)


def restart():
    """A chip that ran empty and was started anew by the sound server: the output is opened again."""
    tone("一/a.flac", 440, seconds=200)
    chip = ROOT / "proc/asound/card0/pcm0p/sub0"
    chip.mkdir(parents=True)
    (chip / "hw_params").write_text("format: S16_LE\nrate: 48000 (48000/1)\nperiod_size: 256\nbuffer_size: 2048\n")
    start = [100]

    def begin(word="RUNNING", anew=True):
        start[0] += anew
        (chip / "new").write_text(f"state: {word}\nowner_pid   : 12\ntrigger_time: {start[0]}.5\ntstamp      : 900.0\ndelay       : 512\nhw_ptr      : 1000\n")
        (chip / "new").rename(chip / "status")

    def opened(text=None):
        return len(re.findall(r" 48000 Hz, \d+ frames\n", log() if text is None else text))

    def server():
        """Stops the chip a moment after the output was closed, and starts it when it is opened."""
        opens, closed = 0, 0
        while True:
            text = log()
            if serving[0] and text.count("so the output is opened again") + text.count("slept for 10.0 s, the") > closed:
                closed += 1
                time.sleep(0.4)
                begin("SETUP")
                stopped.append(opened())
            if opened(text) > opens:
                opens += 1
                if serving[0]:
                    begin()
            time.sleep(0.01)
    serving, stopped = [True], []
    begin()
    process = launch()
    threading.Thread(target=server, daemon=True).start()
    play_all_songs_row(0)
    sounds(440)
    time.sleep(3)
    assert opened() == 1, "a chip that runs on is left alone"
    begin("XRUN", anew=False)
    time.sleep(1)
    assert opened() == 1
    begin()
    wait_for(lambda: opened() == 2, "opened again", 5)
    assert stopped == [1], "not before the chip has stopped"
    assert log().count("44100 Hz") == 1 and "did not stop" not in log(), log()[-900:]
    assert ", waited 512 to 512" in log(), log()[-900:]
    time.sleep(3)
    assert opened() == 2 and state()["word"] == "play", log()[-900:]
    sounds(440, "after the chip was started anew")
    passed("a chip that was started anew is stopped and started")

    begin()
    wait_for(lambda: opened() == 3, "once more", 5)
    time.sleep(1.5)
    begin()
    time.sleep(2.5)
    assert opened() == 3, "the last time is kept until it runs steadily"
    wait_for(lambda: opened() == 4, "the last time", 7)
    time.sleep(1.5)
    begin()
    time.sleep(6)
    assert opened() == 4 and log().count("started anew") == 4, "not again and again"
    assert ", 2048 frames\n" not in log(), "a chip with so little room must not get larger blocks"
    sounds(440, "still")
    passed("not again and again")

    pad("sleep")
    wait_for(lambda: opened() > 4, "a sleep", 6)
    time.sleep(2)
    count = opened()
    serving[0] = False
    begin()
    wait_for(lambda: opened() == count + 1, "a chip that others keep running", 4)
    assert "did not stop" in log()
    sounds(440, "after the sleep")
    passed("after a sleep, and with a chip that never stops")
    quit_player(process)


def once():
    """Through the library of PipeWire the output is opened anew only once, never with the other rate."""
    tone("一/a.flac", 440, seconds=200)
    # Its name is all that the player looks for.
    library = WORK / "libpipewire-0.3.so.0"
    shutil.copy(WORK / "pad.so", library)
    binary = PORT / "mx5kplayer.aarch64"
    binary.write_text(binary.read_text().replace(f"{WORK}/pad.so", str(library)))
    chip = ROOT / "proc/asound/card0/pcm0p/sub0"
    chip.mkdir(parents=True)
    (chip / "hw_params").write_text("format: S16_LE\nrate: 48000 (48000/1)\nperiod_size: 256\nbuffer_size: 2048\n")
    start = [100]

    def begin():
        start[0] += 1
        (chip / "new").write_text(f"state: RUNNING\ntrigger_time: {start[0]}.5\ntstamp      : 900.0\ndelay       : 512\nhw_ptr      : 1000\n")
        (chip / "new").rename(chip / "status")
    begin()
    opens = lambda: re.findall(r"^Sound: \w+, (\d+) Hz", log(), re.M)
    process = launch()
    play_all_songs_row(0)
    sounds(440)
    time.sleep(3)
    begin()
    wait_for(lambda: len(opens()) == 2, "opened again after the chip ran empty", 5)
    sounds(440, "after the chip ran empty")
    time.sleep(3)
    assert opens() == ["48000"] * 2, opens()
    pad("stall")
    wait_for(lambda: len(opens()) == 3, "opened again after a sleep", 6)
    sounds(440, "after a sleep")
    time.sleep(6)
    assert opens() == ["48000"] * 3 and "other rate" not in log() and state()["word"] == "play", (opens(), log()[-900:])
    passed("with PipeWire the output is opened anew only once")
    quit_player(process)


def fixed():
    """MustardOS 2612: after a sleep the chip tells 44100 Hz but plays faster, and runs empty without an end."""
    tone("一/a.flac", 440, seconds=200)
    (ROOT / "usr/lib").mkdir(parents=True)
    (ROOT / "usr/lib/libpipewire-0.3.so.0").symlink_to("libpipewire-0.3.so.0.1612.0")
    (ROOT / "sys/kernel/debug/clk").mkdir(parents=True)
    (ROOT / "sys/kernel/debug/clk/clk_summary").write_text("  pll_audiox4  1 1 98304000\n  pll_gpu  1 1 500000000\n")
    clock = ROOT / "sys/class/rtc/rtc0"
    clock.mkdir(parents=True)
    chip = ROOT / "proc/asound/card0/pcm0p/sub0"
    chip.mkdir(parents=True)
    tools, asked, rate = WORK / "tools", WORK / "asked", WORK / "rate"
    tools.mkdir()
    rate.write_text("44100")
    for name, text in {
        "pw-top": "echo 'R 57 512 48000 the graph'",
        "wpctl": "[ $1 = inspect ] && echo 'id 42, type PipeWire:Interface:Node' || echo 'Volume: 0.45'",
        "pw-cli": f'echo "$@" >> {asked}; if [ $1 = set-param ]; then echo 48000 > {rate}; else touch {WORK}/suspend; fi',
        "chronyc": f"echo chronyc $@ >> {asked}; echo steady > {PAD}; echo '200 OK'",
    }.items():
        (tools / name).write_text(f"#!/bin/sh\n{text}\n")
        (tools / name).chmod(0o755)
    os.environ["PATH"] = f"{tools}:{os.environ['PATH']}"
    going, speeds, empty = [True], {"44100": 1.0, "48000": 1.0}, [False]  # How fast it is at each rate.

    def run():
        """Plays at its true speed. One that is too fast runs empty after a while, as does any when told so."""
        begun, told = time.monotonic(), 0
        while going[0]:
            now = time.monotonic()
            if (WORK / "suspend").exists():
                (WORK / "suspend").unlink()
                (chip / "new").write_text("closed\n")
                (chip / "new").rename(chip / "status")
                time.sleep(0.15)
                begun = time.monotonic()
                continue
            hertz = rate.read_text().strip() or "48000"
            if (speeds[hertz] > 1.02 or empty[0]) and now - begun > 0.18: begun = now
            (chip / "hw").write_text(f"format: S16_LE\nrate: {hertz} ({hertz}/1)\nperiod_size: 256\nbuffer_size: 2048\n")
            (chip / "hw").rename(chip / "hw_params")
            (chip / "new").write_text(f"state: RUNNING\ntrigger_time: {begun:.6f}\ntstamp      : {now:.6f}\ndelay       : 512\n"
                                      f"hw_ptr      : {int((now - begun) * int(hertz) * speeds[hertz]) // 64 * 64}\n")
            (chip / "new").rename(chip / "status")
            (clock / "new").write_text(f"{int(time.time())}\n")
            (clock / "new").rename(clock / "since_epoch")
            time.sleep(0.01)
    thread = threading.Thread(target=run)
    thread.start()
    opens = lambda: log().count("\nSound: pulseaudio, ")
    fast = lambda: re.findall(r"the chip tells (\d+) Hz but plays at (\d+\.\d) %", log())
    try:
        process = launch()
        play_all_songs_row(0)
        sounds(440)
        wait_for(lambda: "End of the answers" in log(), "asked while all is well", 20)
        wait_for(lambda: "Time: " in log(), "the time compared", 12)
        told = [int(n) for n in re.findall(r"plays (\d+) frames a second", log())]
        assert told and all(abs(n - 44100) < 300 for n in told), told
        assert "the graph" in log() and "pll_audiox4" in log() and "pll_gpu" not in log(), log()
        ticks = re.findall(r"Time: ([\d.]+) s by the system in (\d+) s", log())
        assert ticks and all(abs(float(a) - int(b)) < 0.3 for a, b in ticks), log()
        empty[0] = True
        time.sleep(4)
        empty[0] = False
        assert opens() == 1 and not fast() and not asked.exists(), log()[-1500:]
        passed("a chip with the right speed is left at 44100 Hz, even when it runs empty")

        speeds["44100"] = 1.08
        pad("stall")
        wait_for(lambda: "moved to 48000 Hz" in log(), "moved", 8)
        sounds(440, "at 48000 Hz")
        assert len(fast()) == 1 and fast()[0][0] == "44100" and 105 < float(fast()[0][1]) < 111, fast()
        assert asked.read_text() == 'set-param 42 Props { params = [ "audio.rate" 48000 ] }\nsend-command 42 Suspend {}\n', asked.read_text()
        count = opens()
        pad("stall")
        wait_for(lambda: opens() == count + 1, "opened again after the next sleep", 8)
        time.sleep(4)
        assert len(fast()) == 1 and opens() == count + 1 and state()["word"] == "play", log()[-1500:]
        passed("one that plays too fast after a sleep is moved to 48000 Hz, and stays there after the next")

        asked.unlink()
        pad("slew")
        wait_for(asked.exists, "chrony asked before the chip runs empty", 1)
        time.sleep(3)
        assert asked.read_text() == "chronyc -a makestep\n" and opens() == count + 1, asked.read_text()
        assert re.search(r"Clock: that of the system runs at 9[1-6]\.\d % of its speed, .*: 200 OK", log()), log()[-1500:]
        sounds(440, "after the step")
        (tools / "new").write_text(f"#!/bin/sh\necho chronyc $@ >> {asked}\necho '501 Not authorised'\n")
        (tools / "new").chmod(0o755)
        (tools / "new").rename(tools / "chronyc")
        pad("stall")
        wait_for(lambda: opens() == count + 2, "opened again", 8)
        speeds["48000"] = 1.09
        pad("slew")
        wait_for(lambda: asked.read_text().count("makestep") == 4, "asked three more times", 8)
        time.sleep(4)
        assert asked.read_text().count("makestep") == 4 and len(fast()) == 1 and opens() == count + 2, log()[-1500:]
        speeds["48000"] = 1.0
        pad("steady")
        time.sleep(1)
        passed("when it is the clock of the system that runs slow, chrony is asked at once to put it right, but not for ever")
        count += 1

        speeds["48000"] = 1.08
        wait_for(lambda: len(fast()) == 4, "three more times", 20)
        wait_for(lambda: log().count("stopped, to begin anew") == 3, "told", 5)
        time.sleep(5)
        assert len(fast()) == 4 and opens() == count + 4, log()[-1500:]
        speeds["48000"] = 1.0
        sounds(440, "still")
        quit_player(process)
        passed("the output is not opened again for ever")
    finally:
        going[0] = False
        thread.join()


def mended():
    """A sound server that sets itself right after its chip ran empty: more sound waits, once and for good."""
    tone("一/a.flac", 440, seconds=200)
    (ROOT / "usr/lib").mkdir(parents=True)
    (ROOT / "usr/lib/libpipewire-0.3.so.0").symlink_to("libpipewire-0.3.so.0.1406.0")
    chip = ROOT / "proc/asound/card0/pcm0p/sub0"
    chip.mkdir(parents=True)
    (chip / "hw_params").write_text("format: S16_LE\nrate: 48000 (48000/1)\nperiod_size: 1024\nbuffer_size: 8192\n")
    start = [100]

    def begin():
        start[0] += 1
        (chip / "new").write_text(f"state: RUNNING\ntrigger_time: {start[0]}.5\ntstamp      : 900.0\ndelay       : 512\nhw_ptr      : 1000\n")
        (chip / "new").rename(chip / "status")
    begin()
    opens = lambda: re.findall(r"^Sound: \w+, (\d+) Hz, (\d+) frames", log(), re.M)
    process = launch()
    play_all_songs_row(0)
    sounds(440)
    time.sleep(3)
    assert opens() == [("48000", "1024")], opens()
    assert re.search(r"^\[\d+\.\d s, \d\d:\d\d:\d\d\]\nSound server: libpipewire-0.3.so.0.1406.0", log(), re.M), log()[:600]

    # Shortly after a sleep it is the sleep that made it run empty.
    pad("sleep")
    wait_for(lambda: "slept for 10.0 s" in log(), "sleep noticed", 3)
    wait_for(lambda: len(opens()) == 2, "opened again", 5)
    assert opens()[1] == ("48000", "1024"), "the other rate is of no use when the chip runs on"
    time.sleep(2)
    count = len(opens())
    begin()
    wait_for(lambda: "ran empty and was started anew\n" in log(), "told", 3)
    time.sleep(1)
    assert len(opens()) == count and state()["word"] == "play"
    passed("a server that sets itself right is left alone after a sleep")
    quit_player(process)

    process = launch()
    press("start")
    until(word="play")
    sounds(440)
    time.sleep(3)
    assert opens() == [("48000", "1024")], opens()
    before = state()["at"]
    begin()
    wait_for(lambda: opens() == [("48000", "1024"), ("48000", "2048")], "more sound waits", 3)
    assert "did not stop" not in log() and "44100 Hz" not in log(), log()[-900:]
    forced = "PAD opens 2048 with { node.force-quantum = 2048 }"
    assert "PAD opens 1024 with nothing" in log() and forced in log(), re.findall("PAD opens.*", log())
    sounds(440, "with more sound waiting")
    assert before <= state()["at"] <= before + 6, (before, state())
    time.sleep(3)
    for _ in range(3):
        begin()
        time.sleep(1)
    assert len(opens()) == 2 and state()["word"] == "play", "only once"
    speeds = lambda: [float(x) for x in re.findall(r"runs at ([\d.]+) %", log())]
    time.sleep(20)
    assert len(opens()) == 2 and all(abs(x - 100) < 1 for x in speeds()) and speeds(), (opens(), speeds())
    passed(f"more sound waits after the chip ran empty, once: {speeds()} %")
    quit_player(process)

    process = launch()
    press("start")
    until(word="play")
    sounds(440)
    assert opens() == [("48000", "2048")] and forced in log(), opens()
    passed("and from the start the next time")
    quit_player(process)


def awake():
    """The system must not sleep or shut down while music plays, but may do so at any other time."""
    tone("一/a.flac", 440, seconds=200)
    shutil.rmtree(LIGHT.parent)  # Also without a light to switch.
    saver = ROOT / "var/run/battery-saver"
    saver.mkdir(parents=True)
    pause = saver / "mx5kplayer.pause"
    pause.touch()
    process = launch()
    assert not pause.exists(), "one that was left behind goes"
    play_all_songs_row(0)
    wait_for(pause.exists, "held back while it plays", 3)
    press("start")
    wait_for(lambda: not pause.exists(), "not while paused", 3)
    press("start")
    wait_for(pause.exists, "again", 3)
    wait_for(lambda: log().count("Playback: begins") == 2, "told too", 3)  # A moment after the file.
    told = re.findall(r"^Playback: (\w+) at [\d:]+, (\d+\.\d) s after button (\w+)$", log(), re.M)
    assert [(what, name) for what, _, name in told] == [("begins", "a"), ("ends", "start"), ("begins", "start")], log()
    assert all(float(ago) < 3 for _, ago, _ in told), told
    quit_player(process)
    assert not pause.exists() and saver.is_dir()
    passed("the system saves no power while music plays")

    process = launch()
    assert not pause.exists()
    press("start")
    wait_for(pause.exists, "held back", 3)
    player = min(int(p.name) for p in Path("/proc").glob("[0-9]*") if b"./real" in (p / "cmdline").read_bytes())
    os.kill(player, signal.SIGKILL)
    wait_for(lambda: not pause.exists(), "let go after a crash", 5)
    process.wait(20)
    passed("a player that is killed does not keep the system awake")

    # The way of MustardOS: files with the number of the process.
    shutil.rmtree(saver)
    run = ROOT / "run/muos"
    run.mkdir(parents=True)
    holds = [run / "idle_sleep_inhibit", run / "idle_game_inhibit"]
    holds[1].write_text("999999\n")  # Of one that is gone.
    process = launch()
    assert not holds[0].exists() and "Power saving" in log()
    press("start")
    player = lambda: min(int(p.name) for p in Path("/proc").glob("[0-9]*") if b"./real" in (p / "cmdline").read_bytes())
    held = lambda: all(hold.exists() and hold.read_text() == f"{player()}\n" for hold in holds)
    wait_for(held, "both with our number", 3)
    press("start")
    wait_for(lambda: not any(hold.exists() for hold in holds), "not while paused", 3)
    holds[0].write_text("1\n")
    press("start")
    wait_for(lambda: holds[1].exists(), "again", 3)
    assert holds[0].read_text() == "1\n", "that of another program is its own"
    os.kill(player(), signal.SIGKILL)
    wait_for(lambda: not holds[1].exists(), "let go after a crash", 5)
    process.wait(20)
    assert holds[0].read_text() == "1\n"
    passed("neither sleeps the other system, by the number of the process")

    shutil.rmtree(run)
    process = launch()
    press("start")
    until(word="play")
    time.sleep(1)
    assert not saver.exists() and not run.exists() and "Power saving" not in log()
    passed("other systems are left as they are")
    quit_player(process)


def printed():
    """The buttons have the names that the menu of the system knows, which are those printed on them."""
    tone("一/a.flac", 440, seconds=200)
    system, user = (ROOT / p / "emulationstation/es_input.cfg" for p in ("usr/share", "userdata/system/configs"))
    for file in (system, user):
        file.parent.mkdir(parents=True)

    def entry(name, a, b, x, y, guid="030000005e0400008e02000014010000"):
        rows = "".join(f'\t\t<input name="{n}" type="button" id="{i}" value="1" code="305" />\n' for n, i in zip("abxy", (a, b, x, y)))
        return f'\t<inputConfig type="joystick" deviceName="{name}" deviceGUID="{guid}" internal="1">\n{rows}' \
               '\t\t<input name="up" type="hat" id="0" value="1" />\n\t</inputConfig>\n'

    def connect(a, b, x, y, name="TRIMUI Brick Controller", guid="030000005e0400008e02000014010000"):
        Path(f"{PAD}.map").write_text(f"{a} {b} {x} {y} {guid} {name}\n")

    def told(process):
        return re.search(r"^Buttons: (.*)$", log(), re.M)[1]
    known = "compared with the menu of the system"
    both = known + ", A and B exchanged, X and Y exchanged"
    favorites, settings = CONF / "favorites", CONF / "settings"
    marked = lambda: favorites.exists() and "一/a.flac".encode().hex() in favorites.read_text()

    # As KNULLI has it: the names by place for the port, and the printed ones for its menu.
    system.write_text("<?xml version=\"1.0\"?>\n<inputList>\n" + entry("TRIMUI Brick Pro Controller", 6, 5, 7, 8) +
                      entry("TRIMUI Brick Controller", 5, 4, 6, 7) + "</inputList>\n")
    connect(4, 5, 7, 6)
    process = launch()
    assert told(process) == both, log()
    page()  # To Library; the printed B is A for SDL, and the printed A is B.
    press("a", "a", "a", *["dpup"] * 10, "dpdown", "b", "b")
    until(word="play")
    sounds(440)
    page(3)
    press(*["leftshoulder"] * 3)
    pad("+x", wait=1)
    pad("-x")
    wait_for(marked, "holding the printed Y marks the song", 3)
    page(3)
    press("dpdown", "dpdown", "dpdown", "b")
    wait_for(lambda: "swap-ab=1" in settings.read_text(), "the printed A confirms")
    press("a")
    wait_for(lambda: "swap-ab=0" in settings.read_text(), "the setting still exchanges them")
    quit_player(process)
    passed("names by place become the printed ones")

    # Told to use the Xbox layout, KNULLI gives the printed names to the port as well.
    connect(5, 4, 6, 7)
    process = launch()
    assert told(process) == known, log()
    page(3)
    press("dpdown", "dpdown", "dpdown", "a")
    wait_for(lambda: "swap-ab=1" in settings.read_text(), "A confirms")
    press("b")
    wait_for(lambda: "swap-ab=0" in settings.read_text(), "and B after the exchange")
    quit_player(process)
    passed("printed names are left as they are")

    # What the user has set in the menu counts more; a checksum in the GUID and another name do not matter.
    user.write_text("<inputList>" + entry("Another", 4, 5, 7, 6) + "</inputList>")
    connect(4, 5, 7, 6, name="Something", guid="0300fd575e0400008e02000014010000")
    process = launch()
    assert told(process) == known, log()
    quit_player(process)
    connect(1, 0, 2, 3, guid="0300000000000000000000000000ffff")
    process = launch()
    assert told(process) == "not in the menu of the system", log()
    quit_player(process)
    passed("the user's own choice, and an unknown gamepad")


def drift():
    """An output that begins to run too fast, long after any sleep, is set right each time."""
    tone("一/a.flac", 440, seconds=120)
    process = launch()
    play_all_songs_row(0)
    sounds(440)
    speeds = lambda: [float(x) for x in re.findall(r"runs at ([\d.]+) %", log())]
    wait_for(lambda: len(speeds()) == 1, "the first measurement")
    time.sleep(6)
    assert len(speeds()) == 1 and "44100 Hz" not in log(), log()[-900:]
    pad("drift")
    wait_for(lambda: log().count("44100 Hz") == 1, "opened again", 14)
    wait_for(lambda: abs(speeds()[-1] - 100) < 1, "right again", 12)
    assert max(speeds()) > 101.2 and "slept for" not in log(), speeds()
    sounds(440, "after it was set right")
    assert state()["word"] == "play"
    passed(f"an output that runs away is set right: {speeds()} %")

    # At the start it may be done once only, until it has been right for a minute.
    count = len(speeds())
    pad("drift")
    wait_for(lambda: len(speeds()) >= count + 2, "still told", 20)
    assert log().count("44100 Hz") == 1, log()[-900:]
    passed("an output that is never right is not opened again and again")
    quit_player(process)


def starve():
    """Without word from the chip: sound that is missing for a moment, and again and again."""
    tone("一/a.flac", 440, seconds=120)
    process = launch()
    play_all_songs_row(0)
    sounds(440)
    speeds = lambda: [float(x) for x in re.findall(r"runs at ([\d.]+) %", log())]
    opens = lambda: re.findall(r"^Sound: \w+, (\d+) Hz, (\d+) frames", log(), re.M)
    wait_for(lambda: len(speeds()) == 1, "the first measurement")
    pad("starve")
    wait_for(lambda: len(speeds()) == 2, "told", 8)
    assert 95 < speeds()[1] < 98 and re.search(r"longest wait 0\.\d\d s", log()), log()[-600:]
    time.sleep(6)
    assert len(opens()) == 1 and len(speeds()) == 2 and state()["word"] == "play", (opens(), speeds())
    passed(f"sound that is missing for a moment does not open the output again: {speeds()} %")

    before = state()["at"]
    pad("starving")
    wait_for(lambda: opens()[-1] == ("48000", "2048"), "more sound waits", 18)
    assert "missing again and again" in log() and len(opens()) == 3, opens()
    sounds(440, "with more sound waiting")
    count = len(speeds())
    wait_for(lambda: len(speeds()) > count, "measured again", 14)
    time.sleep(9)
    assert abs(speeds()[-1] - 100) < 1 and len(opens()) == 3 and state()["at"] > before, (opens(), speeds())
    passed(f"sound that is missing again and again gets larger blocks, once: {speeds()} %")
    quit_player(process)

    # A kernel that has sound cards but tells nothing of their chips: larger blocks are not kept there.
    (ROOT / "proc/asound/card1").mkdir(parents=True)
    process = launch()
    press("start")
    until(word="play")
    sounds(440)
    assert opens() == [("48000", "1024")], opens()
    passed("larger blocks are not kept for a chip that is not known")

    # Slow without breaks: it is given time, and the blocks stay as they are.
    pad("slow")
    wait_for(lambda: len(opens()) == 3, "after the sleep", 5)
    begun = time.monotonic()
    wait_for(lambda: len(opens()) == 5, "set right in the end", 40)
    waited = time.monotonic() - begun
    count = len(speeds())
    wait_for(lambda: len(speeds()) > count, "measured again", 10)
    assert waited > 17 and abs(speeds()[-1] - 100) < 1 and "2048" not in str(opens()), (waited, opens(), speeds())
    passed(f"a slow output is given time, and is set right after {waited:.0f} s: {speeds()} %")
    quit_player(process)


def panel():
    """The light of a screen that only the display driver of an Allwinner chip switches."""
    shutil.rmtree(LIGHT.parent)
    driver = ROOT / "sys/kernel/debug/dispdbg"
    driver.mkdir(parents=True)
    for name in ("name", "command", "param", "start"):
        (driver / name).write_text("")
    (driver / "info").write_text("120\n")
    orders = []

    def work():
        # The kernel acts while "start" is written. Here an order may be seen late, when the next one is
        # being written, so each is known by the time of its level and none is taken back.
        seen = (driver / "param").stat().st_mtime_ns
        while True:
            at = (driver / "param").stat().st_mtime_ns
            param = (driver / "param").read_text()
            if at != seen and param and (driver / "start").stat().st_mtime_ns >= at and (driver / "start").read_text() == "1\n":
                assert (driver / "name").read_text() in ("disp0", "")
                seen = at
                orders.append(int(param))
                (driver / "info").write_text(param + "\n")
            time.sleep(0.002)
    threading.Thread(target=work, daemon=True).start()

    def level():
        return int((driver / "info").read_text() or -1)

    def darken():
        before = len(orders)
        pad("+back", wait=1.2)
        assert len(orders) == before, "SELECT is still held"
        pad("-back")
        wait_for(lambda: level() == 0, "dark", 3)

    tone("一/a.flac", 440, seconds=200)
    process = launch()
    assert "Screen off: backlight of the display driver" in log() and not orders
    play_all_songs_row(0)
    sounds(440)
    darken()
    sounds(440, "while dark")
    press("back")
    wait_for(lambda: level() == 120, "as bright as before", 3)
    assert orders == [0, 120] and state()["word"] == "play", orders
    (driver / "info").write_text("10\n")
    darken()
    press("back")
    wait_for(lambda: level() == 120, "not as dim as the firmware had made it", 3)
    (driver / "info").write_text("45\n")
    darken()
    press("back")
    wait_for(lambda: level() == 45, "the brightness that was chosen meanwhile", 3)
    passed("the display driver switches the light, and gets its level back")

    darken()
    count = len(orders)
    (driver / "info").write_text("80\n")
    pad("sleep")
    wait_for(lambda: log().rstrip().rfind("LIT") > log().rfind("DARK"), "drawn again after a sleep", 5)
    time.sleep(1)
    assert len(orders) == count and level() == 80, "the firmware has lit it"
    passed("a sleep while dark")

    (driver / "info").write_text("0\n")
    pad("sleep")
    wait_for(lambda: level() == 80, "lit by the player, as when it last looked", 2)
    assert "the light was still out after the sleep" in log()
    time.sleep(1.5)
    (driver / "info").write_text("0\n")
    wait_for(lambda: level() == 80, "and once more when the firmware puts it out later", 2)
    (driver / "info").write_text("80\n")
    passed("a firmware that leaves the light out after a sleep")

    darken()
    player = min(int(p.name) for p in Path("/proc").glob("[0-9]*") if b"./real" in (p / "cmdline").read_bytes())
    os.kill(player, signal.SIGKILL)
    wait_for(lambda: level() == 80, "lit after a crash", 5)
    process.wait(20)
    time.sleep(1)
    assert subprocess.run(["pgrep", "-f", "./real"]).returncode == 1, "nothing is left running"
    passed("a player that is killed in the dark leaves the screen lit")

    process = launch()
    darken()
    run("pkill", "-TERM", "-f", "./real")
    process.wait(20)
    assert level() == 80
    passed("SIGTERM in the dark lights the screen")


def wake():
    """The screen that goes dark by itself: after a sleep its time begins anew."""
    tone("一/a.flac", 440, seconds=200)
    row = re.sub(r"screen-off=\d+", "screen-off=4", (CONF / "settings").read_text())
    (CONF / "settings").write_text(row)
    process = launch()

    def dark():
        return LIGHT.read_text().strip() == "4"

    def stays_lit(label):
        """For most of the four seconds, and then it goes dark."""
        begun = time.monotonic()
        while time.monotonic() - begun < 2.8:
            assert not dark(), f"{label}: dark after {time.monotonic() - begun:.1f} s"
            time.sleep(0.02)
        wait_for(dark, label + ": dark by itself", 3)
    wait_for(dark, "dark by itself", 8)
    press("rightshoulder")  # Not locked: any button lights it.
    stays_lit("after a button")
    time.sleep(5)  # Longer in the dark than the screen would stay lit.
    pad("sleep", wait=0)
    LIGHT.write_text("0\n")  # As the firmware does.
    stays_lit("after a sleep in the dark")
    press("dpup")
    time.sleep(2.5)
    pad("sleep", wait=0)
    stays_lit("after a sleep with the screen on")
    passed("after a sleep the screen stays lit as long as after a button")

    def bright(name):
        shot(name)
        return float(subprocess.run(["convert", str(WORK / f"{name}.png"), "-format", "%[fx:mean]", "info:"],
                                    capture_output=True, text=True, check=True).stdout) > 0.02
    for name in ("dark", "lit"):
        press("dpup")
        assert bright(f"{name}-before"), "a picture"
        if name == "dark":
            wait_for(dark, "dark by itself", 6)
            assert not bright("dark-black"), "a black picture"
        pad("sleep", wait=0)
        LIGHT.write_text("0\n")
        time.sleep(3)
        assert bright(f"{name}-after"), f"{name}: the picture that the display lost is shown again"
    passed("the picture comes back although the display wakes up later than the player")
    press("dpup")
    quit_player(process)


def transfer():
    """Songs sent by a browser while the page for it is open."""
    tone("盤A/01.flac", 440, seconds=20)
    song = (MUSIC / "盤A/01.flac").read_bytes()
    os.environ["MX5KPLAYER_TRANSFER_TEST"] = "0472@192.168.1.23"
    staging = MUSIC / ".mx5kplayer-transfer"
    staging.mkdir()
    (staging / "part").write_bytes(b"half")

    def ask(method, path, body=None, token="", **headers):
        link = http.client.HTTPConnection("127.0.0.1", 8080, timeout=20)
        link.request(method, path, body, {"X-Token": token, **headers})
        answer = link.getresponse()
        text = answer.read().decode()
        link.close()
        return answer.status, text

    def refused():
        with socket.socket() as link:
            return link.connect_ex(("127.0.0.1", 8080)) != 0

    def where(path, n=1, of=1):
        return f"/upload?path={urllib.parse.quote(path, safe='')}&n={n}&of={of}"

    process = launch()
    assert refused(), "nothing listens before the page is open"
    page(3)
    press(*["dpdown"] * 9, "a")
    wait_for(lambda: not refused(), "transfer server")
    assert not (staging / "part").exists()
    shot("01-transfer")
    code, text = ask("GET", "/")
    assert code == 200 and "MX5K Player" in text and "0472" not in text
    assert ask("PUT", where("a.flac"), song) == (403, "login")
    assert ask("POST", "/login", "0000") == (403, "wrong")
    code, token = ask("POST", "/login", "0472")
    assert code == 200 and len(token) == 32
    for path, word in {"盤A/01.flac": "exists", "../out.flac": "name", "/etc/x.flac": "name", "a/../../x.flac": "name", "run.sh": "type"}.items():
        assert ask("PUT", where(path), b"x", token) == (409, word), path
    passed("transfer: refuses strangers, other paths and other files")
    assert ask("PUT", where("新/甲/01 曲.flac"), song, token) == (200, "saved")
    assert (MUSIC / "新/甲/01 曲.flac").read_bytes() == song
    wait_for(lambda: "Library: 2 songs" in log(), "sent song in the library")
    passed("transfer: a song arrives and joins the library")
    press("b")
    wait_for(refused, "server closed")
    passed("transfer: closed with its page")
    quit_player(process)


def picture():
    """SELECT and R1 keep the screen as a PNG file, and do nothing else."""
    tone("一/a.flac", 440, seconds=200)
    process = launch()
    page()
    press("b", "b", "b")
    taken = lambda: sorted(PORT.glob("screenshot-*.png"))

    def differ(a, b):
        return int(subprocess.run(["compare", "-metric", "AE", str(a), str(b), "null:"], capture_output=True, text=True).stderr.split()[0])
    time.sleep(0.5)
    shot("before")
    before = WORK / "before.png"
    pad("+back", "+rightshoulder", "-rightshoulder", wait=0.3)
    pad("+rightshoulder", "-rightshoulder", wait=0.3)  # The message of the first one is on the screen now.
    wait_for(lambda: len(taken()) == 2 and "Picture of the screen: " in log(), "pictures")
    time.sleep(1.2)  # SELECT is still down, longer than it takes to darken the screen.
    shot("told")
    pad("-back")
    assert "DARK" not in log(), log()
    files = taken()
    for file in files:
        size = run("identify", "-format", "%m %wx%h", file, capture_output=True, text=True).stdout
        assert size == "PNG 640x480" and differ(before, file) == 0, (file, size, differ(before, file))
    passed(f"{len(files)} pictures, each as the screen was before")
    assert differ(before, WORK / "told.png") > 0
    time.sleep(3)
    shot("after")
    assert differ(before, WORK / "after.png") == 0
    passed("a message tells of it for three seconds; the page is the same")

    PORT.chmod(0o555)
    pad("+back", "+rightshoulder", "-rightshoulder", "-back", wait=1)
    PORT.chmod(0o755)
    shot("failed-to-save")
    assert taken() == files and differ(before, WORK / "failed-to-save.png") > 0 and process.poll() is None, log()
    passed("a folder that cannot be written")
    page()
    time.sleep(0.5)
    shot("next-page")
    assert differ(before, WORK / "next-page.png") > 5000 and taken() == files
    passed("R1 alone still changes the page")
    pad("+back", wait=1.5)
    assert "DARK" in log(), log()
    pad("-back", "+rightshoulder", "-rightshoulder")
    assert taken() == files
    press("back")
    passed("holding SELECT still darkens the screen, where no picture is taken")
    quit_player(process)


def held():
    """The system stops the player for a menu of its own, and lets it go on, as plumOS does for the power button."""
    tone("一/a.flac", 440, seconds=200)
    # The headphones of the GKD Pixel2 there: the cable never changes, and the pin tells it.
    JACK.mkdir(parents=True)
    (JACK / "name").write_text("HEADPHONE\n")
    (JACK / "state").write_text("0\n")
    (ROOT / "proc/device-tree").mkdir(parents=True)
    (ROOT / "proc/device-tree/compatible").write_bytes(b"some,handheld\0rockchip,rk3326\0")
    memory = ROOT / "dev/mem"
    memory.parent.mkdir(parents=True, exist_ok=True)

    def plug(yes):
        """The other pins are high, to show that only this one counts."""
        with memory.open("r+b" if memory.exists() else "wb") as file:
            file.truncate(0xff261000)
            file.seek(0xff260050)
            file.write((0xffffffff if yes else 0xffffffff ^ 1 << 22).to_bytes(4, "little"))
    plug(False)
    process = launch()
    assert "Headphones: pin gpio2:22\nHeadphones: out" in log(), log()
    play_all_songs_row(0)
    sounds(440)
    page(3)  # Back to Now Playing.
    time.sleep(5)
    player = min(int(p.name) for p in Path("/proc").glob("[0-9]*") if b"./real" in (p / "cmdline").read_bytes())
    light = lambda: LIGHT.read_text().strip()

    def menu(seconds, *buttons):
        os.kill(player, signal.SIGSTOP)
        time.sleep(seconds)
        press(*buttons)
        os.kill(player, signal.SIGCONT)

    opened = log().count("PAD opens")
    taken = []
    recorder = threading.Thread(target=lambda: taken.append(record(6)[0]))
    recorder.start()
    time.sleep(1)
    menu(1.5, "dpdown", "start", "b")
    recorder.join()
    size = RATE // 50
    quiet = "".join("-" if max(map(abs, taken[0][i:i + size])) < 20 else "x" for i in range(0, len(taken[0]) - size, size))
    assert len(re.findall("-+", quiet.strip("-"))) == 1 and quiet.endswith("x" * 100), quiet
    assert "for the system had stopped the player" in log() and log().count("PAD opens") == opened, log()
    assert state()["word"] == "play"
    passed("the music goes on without a second gap, and the buttons for the menu do nothing")
    press("start")
    until(word="pause")
    menu(4, "start")
    time.sleep(1)
    assert state()["word"] == "pause" and log().count("PAD opens") == opened and "stands still" not in log(), log()
    press("start")
    until(word="play")
    sounds(440)
    passed("the same while paused, and buttons work again")

    pad("+back", wait=1.2)
    pad("-back")
    wait_for(lambda: light() == "4", "dark")
    time.sleep(1)
    assert light() == "4"
    os.kill(player, signal.SIGSTOP)
    wait_for(lambda: light() == "0", "lit for the menu", 1.5)
    LIGHT.write_text("4\n")  # The system goes to sleep from its menu.
    time.sleep(1)
    assert light() == "4", "lit only once"
    os.kill(player, signal.SIGCONT)
    wait_for(lambda: light() == "0", "lit afterwards", 2)
    time.sleep(1)
    # The player writes the light again and again after that, and it is empty for an instant each time.
    wait_for(lambda: log().rfind("LIT") > log().rfind("DARK") and light() == "0" and state()["word"] == "play", "still lit", 1)
    press("start")
    until(word="pause")
    press("start")
    until(word="play")
    passed("stopped in the dark: lit at once for the menu, and afterwards, without a lock")

    plug(True)
    wait_for(lambda: "Headphones: in" in log() and "silent for a moment" in log(), "headphones in", 3)
    time.sleep(2)
    assert state()["word"] == "play"
    plug(False)
    until(word="pause", timeout=3)
    press("start")
    until(word="play")
    passed("the pin tells of the headphones where the cable does not")
    # A driver that tells of it late.
    plug(True)
    (JACK / "state").write_text("1\n")
    time.sleep(1.5)
    until(word="play")
    plug(False)
    until(word="pause", timeout=2)
    time.sleep(0.5)
    assert log().rfind("Headphones: out") > log().rfind("Headphones: in"), log()
    (JACK / "state").write_text("0\n")
    quit_player(process)
    passed("the pin counts before the driver has told of it")
    # Without the cable the pin is read on the GKD Pixel2 only.
    shutil.rmtree(JACK)
    process = launch()
    assert "Headphones: unknown" in log(), log()
    quit_player(process)
    (ROOT / "proc/device-tree/compatible").write_bytes(b"gamekiddy,gkd-pixel2\0rockchip,rk3326\0")
    process = launch()
    assert "Headphones: pin gpio2:22\nHeadphones: out" in log(), log()
    quit_player(process)
    passed("the pin is read on the GKD Pixel2 whatever the driver offers")


def screens(size, language):
    """Pictures of the pages, for review by eye."""
    os.environ["MX5KPLAYER_TRANSFER_TEST"] = "0472@192.168.100.123"
    run("convert", "-size", "500x500", "gradient:teal-navy", WORK / "cover.jpg")
    names = ["風の記憶 — とても長い曲名の表示確認　ＪＰ ｶﾀｶﾅ / English", "Blue Hour", "雨のあと", "夜明け", "Interlude", "青空へ", "Night Train", "終曲",
             "One More", "十曲目"]
    for i, name in enumerate(names):
        tone(f"盤{i}/{i:02d}.flac", 300 + 40 * i, title=name, album=f"アルバム {name}", track=i + 1, seconds=90,
             art=WORK / "cover.jpg" if i % 2 == 0 else None)
    process = launch()
    shot("01-start")
    open_category(1)
    time.sleep(2)
    shot("02-tracks")
    press("y")
    shot("03-menu")
    press("dpdown", "a")
    until(word="play")
    pad("+b", wait=0.8)
    pad("-b")
    pad("+y", wait=0.8)
    pad("-y")
    press("dpright", "dpright", "a", "dpright", "a", "a")
    time.sleep(2)
    shot("04-playing")
    press("dpup", "dpright", "dpright")
    shot("05-seek")
    press("b", "righttrigger")
    time.sleep(2)
    shot("05b-cover")
    press("x")
    time.sleep(1)
    shot("06-info-file")
    press("rightshoulder")
    shot("07-info-song")
    press("rightshoulder", "leftshoulder", "dpright")
    time.sleep(2)
    shot("08-info-artist")
    press("b", "rightshoulder", "b", "b")
    shot("09-library")
    press(*["dpup"] * 10, "a")
    time.sleep(4)
    shot("10-recent")
    press("b", *["dpdown"] * 7, "a")
    shot("11-search")
    press("b", "rightshoulder")
    shot("12-queue")
    press("y")
    shot("13-queue-menu")
    press("b", "rightshoulder")
    shot("14-settings")
    press(*["dpdown"] * 10)
    shot("15-settings-end")
    press("dpup", "a")
    time.sleep(0.5)
    shot("16-transfer")
    press("b", "dpup", "a")
    shot("17-folders")
    press("b")
    pages = sorted(str(p) for p in WORK.glob("[01]*.png"))
    run("montage", *pages, "-tile", "4x", "-geometry", "640x+6+6", WORK / f"all-{size}-{language}.png")
    quit_player(process)


SERVER = []
if __name__ == "__main__":
    part, *rest = sys.argv[1].split(":")
    signal.alarm(170)
    install(f"language={rest[1]}\nscreen-off=0\n" if part == "screens" else None if part == "first" else "language=ja\nscreen-off=0\n")
    screen(rest[0] if rest else "640x480")
    SERVER.append(sound_server())
    try:
        globals()[part](*rest)
    except BaseException:
        subprocess.run(["import", "-window", "root", str(WORK / "failed.png")])
        print("\n".join(log().splitlines()[-25:]))
        raise
