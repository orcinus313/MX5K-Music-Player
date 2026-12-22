"""Drive the packaged launcher end to end. Runs inside the build container (see run.sh).

The arm64 programs run under QEMU user mode through small wrappers in an installed
copy; the launcher itself is the packaged file, unchanged.
"""
import array
import glob
import http.client
import math
import os
from pathlib import Path
import shutil
import signal
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.parse
import zipfile

WORK = Path("/work")
PORTS = WORK / "roms/ports"
PORT = PORTS / "mx5kmusic"
MUSIC = WORK / "roms/music"
CONF = PORT / "conf"
PAD = WORK / "pad"
XDG = WORK / "xdg"
PIDFILE = Path("/tmp/mx5kmusic-mpd.pid")
LIGHT = WORK / "backlight/panel/bl_power"  # A plain file stands in for the sysfs control.
FORMATS = {"flac": ["-c:a", "flac"], "mp3": ["-c:a", "libmp3lame"], "ogg": ["-c:a", "libvorbis"],
           "opus": ["-c:a", "libopus"], "m4a": ["-c:a", "aac"], "aac": ["-c:a", "aac"],
           "alac.m4a": ["-c:a", "alac"], "wav": ["-c:a", "pcm_s16le"], "aiff": ["-c:a", "pcm_s16be"]}


def run(*args, **kw):
    return subprocess.run([str(a) for a in args], check=True, **kw)


def wait_for(check, label, timeout=40):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        value = check()
        if value:
            return value
        time.sleep(0.1)
    raise AssertionError(f"timed out: {label}; {status()}")


def passed(label):
    print("PASS", label, flush=True)


def tone(path, frequency, *codec, title, album, art=None, track=None, seconds=20, artist="試験の音", genre=None):
    path.parent.mkdir(parents=True, exist_ok=True)
    cover = ["-i", art, "-map", "0:a", "-map", "1:v", "-c:v", "copy", "-disposition:v", "attached_pic"] if art else []
    run("ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
        f"sine=frequency={frequency}:sample_rate=44100:duration={seconds}", *cover, "-ac", 2, *codec,
        *(["-metadata", f"track={track}"] if track else []), *(["-metadata", f"genre={genre}"] if genre else []),
        "-metadata", f"title={title}", "-metadata", f"artist={artist}", "-metadata", f"album={album}", path)


def install():
    with zipfile.ZipFile("/mx5kmusic.zip") as archive:
        for item in archive.infolist():
            assert not item.filename.startswith(("/", "..")) and (item.external_attr >> 28) == 8
        archive.extractall(PORTS)
    (PORTS / "PortMaster").mkdir()
    (PORTS / "PortMaster/control.txt").write_text('directory="work/roms"\nCFW_NAME="ROCKNIX"\n')
    # QEMU's helper thread would trip MPD's start-up thread check, so it sees a plain status file.
    status = WORK / "qemu/proc/self/status"
    status.parent.mkdir(parents=True)
    status.write_text("Name:\tmpd\nThreads:\t1\n")
    run("aarch64-linux-gnu-g++-12", "-std=c++17", "-shared", "-fPIC", "-O1", "-I/usr/include/SDL2",
        "-I/usr/include/aarch64-linux-gnu/SDL2", "/port/tests/pad.cpp", "-o", WORK / "pad.so", "-lSDL2",
        "-static-libstdc++")
    os.mkfifo(PAD)
    for name, extra in (("mpd", ""), ("gkd-dap-ui", f"-E LD_PRELOAD={WORK}/pad.so -E TEST_PAD={PAD}")):
        binary = PORT / "bin" / name
        binary.chmod(0o755)  # zipfile does not restore the mode; the launcher does this itself.
        binary.rename(binary.with_name(name + ".real"))
        binary.write_text(f'#!/bin/sh\nexec qemu-aarch64-static -L {WORK}/qemu {extra} "$0.real" "$@"\n')


def sockets():
    return glob.glob("/tmp/mx5kmusic.*/mpd.sock")


def mpd(command):
    with socket.socket(socket.AF_UNIX) as link:
        link.settimeout(20)
        link.connect(sockets()[0])
        with link.makefile("rwb") as stream:
            assert stream.readline().startswith(b"OK MPD")
            stream.write((command + "\n").encode())
            stream.flush()
            rows = []
            for raw in stream:
                line = raw.decode().rstrip("\n")
                if line == "OK":
                    return rows
                assert not line.startswith("ACK"), (command, line)
                rows.append(line)
    raise AssertionError("MPD closed the connection")


def status(verb="status"):
    return dict(row.split(": ", 1) for row in mpd(verb))


def files():
    return {row[6:] for row in mpd("listall") if row.startswith("file: ")}


def level(seconds=1.0):
    """RMS of what reaches the sound server."""
    count = int(44100 * 2 * 2 * seconds)
    with subprocess.Popen(["parec", "-d", "test.monitor", "--format=s16le", "--rate=44100", "--channels=2",
                           "--latency-msec=50"], stdout=subprocess.PIPE) as recorder:
        data = array.array("h", recorder.stdout.read(count))
        recorder.terminate()
    return math.sqrt(sum(x * x for x in data) / len(data))


def pad(*lines):
    with PAD.open("w") as fifo:
        fifo.write("".join(line + "\n" for line in lines))
    time.sleep(0.5)


def press(*names):
    for name in names:
        pad("+" + name, "-" + name)


def lit():
    return LIGHT.read_text().strip() == "0"


def blank():
    pad("+back")
    wait_for(lambda: LIGHT.read_text().strip() == "4", "screen off")


def screen_off():
    """Playback is running when this starts and when it ends."""
    press("back")
    time.sleep(1)
    assert lit(), "a short SELECT press must not blank the screen"

    blank()
    pad("-back")
    time.sleep(1)
    assert not lit() and status()["state"] == "play" and level() > 500
    run("xdotool", "key", "XF86AudioRaiseVolume")
    time.sleep(0.5)
    assert not lit(), "volume keys must leave the screen off"
    passed("SELECT held: screen off, sound goes on")

    press("start")
    assert lit() and status()["state"] == "play", "the waking press must do nothing else"
    press("start")
    wait_for(lambda: status()["state"] == "pause", "pause after waking")
    press("start")
    wait_for(lambda: status()["state"] == "play", "resume after waking")
    blank()
    pad("-back")
    press("back")
    time.sleep(1)
    assert lit(), "SELECT wakes the screen too"
    passed("first press only wakes the screen")

    # One button that is both SELECT and the hotkey, as ROCKNIX has it on the Powkiddy X55.
    for both in (("back", "guide"), ("guide", "back")):
        down, up = ["+" + name for name in both], ["-" + name for name in both]
        pad(*down)
        wait_for(lambda: not lit(), f"screen off with {both}")
        pad(*up)
        time.sleep(1)
        assert not lit(), both
        pad(*down)
        time.sleep(1.5)
        assert lit(), f"{both} wakes the screen and does not darken it again"
        pad(*up)
        pad(*down, *up)
        time.sleep(1)
        assert lit() and status()["state"] == "play", both
    passed("SELECT that is also the hotkey")

    # The firmware lights the panel after a suspend; the next press is then an ordinary one.
    blank()
    pad("-back")
    LIGHT.write_text("0\n")
    press("start")
    wait_for(lambda: status()["state"] == "pause", "pause after a firmware resume")
    press("start")
    wait_for(lambda: status()["state"] == "play", "resume after a firmware resume")
    passed("firmware resume is noticed")


def played(count=None, timeout=40):
    """Queue positions heard in turn, until playback stops or count songs have started."""
    heard = []

    def step():
        now = status()
        if now["state"] == "play" and "song" in now and (not heard or heard[-1] != int(now["song"])):
            heard.append(int(now["song"]))
        return now["state"] == "stop" or (count and len(heard) >= count)

    wait_for(step, f"end of playback, heard {heard}", timeout)
    return heard


def album_playback(names):
    """Starts on Settings with the list of albums open in Library."""
    folder = MUSIC / "00 連続再生"
    # Titles run against the track numbers, so title order would show.
    uris = [f"{folder.name}/{title}.flac" for title in "dcba"]
    for number, uri in enumerate(uris, 1):
        tone(MUSIC / uri, 300 + 50 * number, "-c:a", "flac", title=Path(uri).stem, album="連続再生", track=number, seconds=3)
    wait_for(lambda: files() == names | set(uris), "new album in library")
    wait_for(lambda: "updating_db" not in status(), "album update")
    time.sleep(3)  # The player reads the new catalog.
    mpd('add "盤B/01.flac"')  # An older queue must not be played after the album.

    def queue():
        return [row.split(":", 1)[1].removeprefix("file: ") for row in mpd("playlist")]

    press("leftshoulder", "leftshoulder", *["dpup"] * 5, "a", "dpdown", "dpdown", "a")
    wait_for(lambda: status()["state"] == "play", "album playback")
    assert queue() == uris, queue()
    assert played() == [2, 3]
    screenshot("06-album-finished")
    assert level() < 1
    passed("album plays from the chosen song to its end and stops")

    version = status()["playlist"]
    press("start")
    assert played() == [0, 1, 2, 3]
    passed("START after the end plays the album from its first song")

    mpd("repeat 1")
    press("rightshoulder", "dpdown", "a")
    assert played(count=3) == [3, 0, 1]
    assert status()["playlist"] == version, "the same album must not be queued again"
    mpd("repeat 0")
    passed("repeat goes round within the album")

    press("rightshoulder", "dpup", "dpup", "y", "a")  # Second song, from its menu, which leaves Library open.
    assert played() == [1, 2, 3]
    mpd("random 1")
    press("a")
    heard = played()
    assert heard[0] == 1 and sorted(heard) == [0, 1, 2, 3], heard
    mpd("random 0")
    passed("song menu and shuffle stay within the album")

    press("rightshoulder", "b", "dpdown", "dpdown", "a", "a")
    wait_for(lambda: status()["state"] == "play", "other album")
    assert queue() == ["盤A/01.flac"], queue()
    passed("another album replaces the queue")

    mpd("clear")
    shutil.rmtree(folder)
    wait_for(lambda: files() == names, "album removed")


def browse(names):
    """Folders, genres, artists and the search, from the list of categories."""
    # Titles run against the numbers, and the file names need counting.
    first = [f"00a/{title}.flac" for title in "cba"] + ["00a/d.flac"]
    second = [f"00b/{name}.flac" for name in (1, 2, 10)]
    for number, uri in enumerate(first, 1):
        tone(MUSIC / uri, 400, "-c:a", "flac", title=Path(uri).stem, album="甲", track=number, seconds=3,
             artist="客演" if number == 4 else "0奏者", genre=None if number == 4 else "0試験")
    for uri, title in zip(second, ("ｱﾒのうた", "Zebra", "Mango")):
        tone(MUSIC / uri, 500, "-c:a", "flac", title=title, album="乙", artist="0奏者", genre="0試験")
    process = launch()
    everything = names | set(first) | set(second)
    assert files() == everything
    mpd("clear")
    wait_for(lambda: "updating_db" not in status(), "update of the new folders")
    time.sleep(8)  # The player reads the new catalog, and nothing outside it tells when.

    def started(uris, position):
        wait_for(lambda: [row.split("file: ", 1)[1] for row in mpd("playlist")] == uris, f"queue {uris}", 10)
        wait_for(lambda: (status()["state"], status().get("song")) == ("play", str(position)), f"song {position}", 10)

    folders = sorted({str(Path(uri).parent) if "/" in uri else "" for uri in everything}, key=str.encode)
    press("rightshoulder", *["dpdown"] * 6, "a", *["dpdown"] * folders.index("00a"), "a")
    screenshot("17-folder")
    press("dpdown", "a")
    started(first, 1)
    assert played() == [1, 2, 3]
    press("rightshoulder", "b", "dpdown", "a", "a")
    started(second, 0)
    passed("a folder plays on by track number, or by file name")

    press("rightshoulder", "b", "b", "dpup", "a", "a")
    screenshot("18-genre")
    press("dpdown", "a")
    started(first[:3] + second, 1)
    press("rightshoulder", "b", "y")
    screenshot("19-genre-menu")
    press("b")
    passed("a genre plays on, album by album")

    press("b", "dpup", "dpup", "a", "y")
    screenshot("20-artist-menu")
    press("a")
    started(first[:3] + second, 0)  # Without the guest on the first album.
    passed("all songs of an artist are played")

    # Hiragana finds half-width katakana: あ is the first key, め the tenth of the third row.
    press("b", *["dpdown"] * 4, "a", "a", "dpdown", "dpdown", *["dpright"] * 9, "a")
    screenshot("21-search-keyboard")
    press("start")
    screenshot("22-search-results")
    press("a")
    started([second[0]], 0)  # In place of the songs of the artist.
    # Hiragana is followed by one set of letters, and ZE finds Zebra.
    press("rightshoulder", "b", "a", "y", "dpright", "dpright", "dpright", "dpright", "a", "dpdown", "dpdown", *["dpleft"] * 3)
    screenshot("21-search-letters")
    press("b", "a", "y", *["dpdown"] * 2, "dpright", "a", *["dpup"] * 2, *["dpright"] * 3, "a", "start", "a")
    started([second[1]], 0)
    passed("a found song becomes the whole queue")
    press("rightshoulder", "y")
    screenshot("23-search-menu")
    press("dpdown", "a")
    started(second, 0)
    passed("the album of a found song is played")
    mpd("pause 1")  # What follows must not play anything.
    # The extension is not searched: an F finds nothing here but names with one.
    press("b", "a", "y", *["dpright"] * 5, "a")
    screenshot("22-search-extension-keyboard")
    press("start")
    screenshot("22-search-extension")
    press("b", "a", "y", *["dpdown"] * 2, "dpright", "a", "start")
    # Changing the search from the menu to what is not there; confirming opens the keyboard again.
    press("y", *["dpdown"] * 6, "a", "a", "start")
    screenshot("24-search-nothing")
    press("a")
    screenshot("25-search-again")
    press("b", "b")
    # Leaving the empty keyboard returns to the categories.
    press("a", "b", *["dpup"] * 9, "dpdown")
    screenshot("26-search-left")
    assert status("currentsong")["file"] == second[0] and status()["state"] == "pause", status()
    passed("search with the gamepad")

    # A song from the list of all songs joins the queue, and its place there is not shown.
    single = PORT / "conf/layout.single"

    def queue():
        return [row.split("file: ", 1)[1] for row in mpd("playlist")]

    def marked(uri):
        wait_for(lambda: (single.read_text().strip() if single.exists() else "") == uri, f"mark {uri!r}", 5)

    marked("")
    press("a", "a", "start")
    wait_for(lambda: status()["state"] == "pause", "pause of a single song", 5)
    chosen = status("currentsong")["file"]
    assert queue() == second + [chosen] and status()["song"] == "3", (queue(), status())
    marked(chosen)
    time.sleep(1)
    screenshot("27-all-songs-left")
    passed("a song from all songs joins the queue")

    pad("+back", "+start")
    assert_clean(process, "browse-single")
    process = launch()
    time.sleep(2)
    marked(chosen)
    screenshot("28-all-songs-restarted")
    passed("the mark of a single song outlives a restart")
    mpd("seekcur 0")
    press("lefttrigger")
    wait_for(lambda: status()["song"] == "2", "song before", 5)
    marked("")
    mpd("pause 1")
    time.sleep(1)
    screenshot("29-queue-again")
    # The same song again is not queued twice, and chosen from the queue it has its place.
    press("rightshoulder", "dpdown", "a", "a", "start")
    wait_for(lambda: (status().get("song"), status()["state"]) == ("3", "pause"), "the single song again", 5)
    assert queue() == second + [chosen], queue()
    marked(chosen)
    # Found by the search instead, it becomes the whole queue: covered above.
    press("rightshoulder", "rightshoulder", "a", "start")
    marked("")
    passed("other songs of the queue show their place")

    press("leftshoulder", "y")
    screenshot("30-all-songs-menu")
    press("dpdown", "a")
    wait_for(lambda: (status()["state"], status()["random"], len(queue())) == ("play", "1", len(everything)),
             "all songs shuffled", 10)
    assert set(queue()) == everything and status("currentsong")["file"] == chosen, (queue(), status("currentsong"))
    marked("")
    time.sleep(1)
    screenshot("31-all-songs-shuffled")
    press("a")  # Now Playing is open, with its play button chosen.
    wait_for(lambda: status()["state"] == "pause", "pause on Now Playing", 5)
    passed("all songs are shuffled from the chosen one")

    # Two favorites, the second of them chosen.
    mpd("random 0")
    press("rightshoulder", "y", *["dpdown"] * 5, "a", "dpdown", "y", *["dpdown"] * 5, "a")
    press("b", *["dpdown"] * 8, "a", "dpdown", "y")
    screenshot("32-favorites-menu")
    press("dpdown", "a")
    wait_for(lambda: (status()["state"], status()["random"], len(queue()), status().get("song")) == ("play", "1", 2, "1"),
             "favorites shuffled", 10)
    press("righttrigger")
    wait_for(lambda: status().get("song") == "0", "the other favorite", 5)
    press("righttrigger")
    wait_for(lambda: status()["state"] == "stop", "end after each favorite once", 5)
    mpd("random 0")
    passed("favorites are shuffled from the chosen one")

    # Holding Y on Now Playing marks the song. A short press does nothing.
    def stored():
        return len((CONF / "favorites").read_text().splitlines()) - 1

    def hold_y():
        pad("+y")
        time.sleep(1)
        pad("-y")

    mpd("play 0")
    mpd("pause 1")
    time.sleep(1)
    assert stored() == 2
    screenshot("33-favorite-playing")
    hold_y()
    assert stored() == 1
    screenshot("34-favorite-removed")
    hold_y()
    assert stored() == 2
    press("y", "y", "y")
    time.sleep(1)
    assert stored() == 2
    press("rightshoulder", "b", *["dpup"] * 8, "a")
    screenshot("36-favorites-in-all-songs")
    press("rightshoulder")
    screenshot("37-favorites-in-queue")
    passed("holding Y on Now Playing marks a favorite")

    # The repeat button goes from off to the queue, to the song, and to off again.
    def repeat_button():
        pad("+b")
        time.sleep(1)
        pad("-b")  # Now Playing, with its play button chosen.
        press("dpright", "dpright", "dpright")

    def repeats(repeat, single):
        wait_for(lambda: (status()["repeat"], status()["single"]) == (repeat, single), f"repeat {repeat} {single}", 5)

    def at(position):
        wait_for(lambda: (status()["state"], status().get("song")) == ("play", position), f"song {position}", 5)

    repeats("0", "0")
    repeat_button()
    press("a")
    repeats("1", "0")
    screenshot("38-repeat-queue")
    press("a")
    repeats("1", "1")
    screenshot("39-repeat-one")
    mpd("play 0")
    for _ in range(2):
        length = float(status()["duration"])
        mpd(f"seekcur {length - 1.5}")
        wait_for(lambda: float(status().get("elapsed", length)) < length - 1.6, "the song again", 10)
        assert (status()["state"], status()["song"]) == ("play", "0"), status()
    passed("one song is repeated")
    press("righttrigger")
    at("1")
    repeats("1", "1")
    press("righttrigger")  # Past the last song.
    at("0")
    press("lefttrigger")
    at("1")
    press("dpleft", "dpleft", "a")  # The button for the next song.
    at("0")
    repeats("1", "1")
    passed("other songs can be chosen while one is repeated")

    pad("+back", "+start")
    assert_clean(process, "browse-repeat")
    process = launch()
    time.sleep(2)
    repeats("1", "1")
    repeat_button()
    screenshot("40-repeat-one-restarted")
    press("a")
    repeats("0", "0")
    passed("repeating one song outlives a restart, and is turned off")

    # A chosen song shows Now Playing, where confirming again pauses. In a list it would play on.
    songs = ["盤A/01.flac", "盤B/01.flac"]
    mpd("clear")
    for uri in songs:
        mpd(f'add "{uri}"')
    mpd('save "曲順"')

    def playing(uri, state="play"):
        wait_for(lambda: (status()["state"], status("currentsong").get("file")) == (state, uri), f"{state} {uri}", 5)

    time.sleep(2)  # The player reads the names of the playlists.
    press(*["dpleft"] * 3)  # Now Playing keeps its chosen button: from repeat back to play.
    press("rightshoulder", *["dpdown"] * 8, "a", "a")
    time.sleep(1)
    press("dpdown", "a")
    playing(songs[1])
    screenshot("41-playlist-song-chosen")
    press("a")
    playing(songs[1], "pause")
    press("rightshoulder", "y", "a")
    playing(songs[1])
    screenshot("42-playlist-song-from-menu")
    press("dpup", "a")
    playing(songs[0])
    mpd("stop")
    # The same in the list of all songs.
    press("rightshoulder", "b", "b", *["dpup"] * 7, "a", "a")
    wait_for(lambda: status()["state"] == "play", "a song of all songs", 5)
    press("a")
    wait_for(lambda: status()["state"] == "pause", "pause on Now Playing", 5)
    mpd("stop")
    press("rightshoulder", "y", "a")
    wait_for(lambda: status()["state"] == "play", "a song from its menu", 5)
    screenshot("43-song-from-menu")
    mpd("stop")
    press("a")
    wait_for(lambda: status()["state"] == "play", "the song again", 5)
    screenshot("44-song-chosen")
    mpd('rm "曲順"')
    passed("a chosen song shows Now Playing, one played from its menu does not")

    # Y held with up and down moves a song. It is stored when Y is let go.
    def ordered(expected, rows):
        wait_for(lambda: rows() == expected, f"order {expected}", 5)

    def moved(order, start, end):
        order = list(order)
        order.insert(end, order.pop(start))
        return order

    def move(*steps):
        pad("+y")
        press(*steps)
        pad("-y")

    order = first + ["盤A/01.flac", "盤B/01.flac"]
    mpd("clear")
    for uri in order:
        mpd(f'add "{uri}"')
    mpd("play 5")
    time.sleep(1)
    press("rightshoulder", "rightshoulder", *["dpup"] * 12)
    pad("+y")
    press("dpdown", "dpdown")
    screenshot("45-queue-moving")
    assert queue() == order, "stored before Y was let go"
    pad("-y")
    order = moved(order, 0, 2)
    ordered(order, queue)
    time.sleep(0.5)
    screenshot("46-queue-moved")
    playing("盤B/01.flac")
    # The song that plays is moved without a break.
    press(*["dpdown"] * 12)
    before = float(status()["elapsed"])
    move("dpup")
    order = moved(order, 5, 4)
    ordered(order, queue)
    playing("盤B/01.flac")
    assert float(status()["elapsed"]) > before and status()["song"] == "4", status()
    mpd("pause 1")
    # Holding up runs to the first row, and the next move takes the same song.
    pad("+y")
    pad("+dpup")
    time.sleep(1.5)
    pad("-dpup")
    pad("-y")
    order = moved(order, 4, 0)
    ordered(order, queue)
    move("dpdown")
    order = moved(order, 0, 1)
    ordered(order, queue)
    # Letting go of Y first must not go on through the list.
    pad("+y")
    pad("+dpdown")
    pad("-y")
    time.sleep(1.5)
    pad("-dpdown")
    wait_for(lambda: queue() != order, "a move that ends with Y", 5)
    time.sleep(0.5)
    at_row = queue().index("盤B/01.flac")
    order = moved(order, 1, at_row)
    assert queue() == order, (queue(), order)
    press("a")
    playing("盤B/01.flac")
    mpd("pause 1")
    # There and back, beyond the ends and left and right change nothing.
    version = status()["playlist"]
    move("dpdown", "dpup")
    press(*["dpup"] * 12)
    move("dpup")
    press("dpright", "dpright", "dpleft")
    time.sleep(0.5)
    assert status()["playlist"] == version and queue() == order
    # Y alone still opens the menu, pressed for long too.
    press("dpdown", "y", "a")
    playing(order[1])
    mpd("pause 1")
    pad("+y")
    time.sleep(1)
    pad("-y")
    screenshot("47-queue-menu")
    press("b")
    # Another button ends the move and does its own work.
    pad("+y")
    press("dpup", "leftshoulder")
    pad("-y")
    order = moved(order, 1, 0)
    ordered(order, queue)
    passed("songs of the queue are moved with Y")

    mpd('save "並べ替え"')
    time.sleep(2)

    def stored_list():
        return [row.split("file: ", 1)[1] for row in mpd('listplaylist "並べ替え"') if row.startswith("file: ")]

    # Library is open now, in the list of all songs.
    press("b", *["dpdown"] * 7, "a", "a")
    time.sleep(1)
    move("dpdown", "dpdown", "dpdown")
    saved = moved(order, 0, 3)
    ordered(saved, stored_list)
    move("dpup")
    saved = moved(saved, 3, 2)
    ordered(saved, stored_list)
    pad("+y")
    pad("+dpdown")
    time.sleep(1.5)
    pad("-dpdown")
    pad("-y")
    saved = moved(saved, 2, 5)
    ordered(saved, stored_list)
    time.sleep(0.5)
    screenshot("48-playlist-moved")
    assert queue() == order, "the queue keeps its order"
    press("y")
    screenshot("49-playlist-menu")
    press("b", "a")
    playing(saved[5])
    mpd("stop")
    mpd('rm "並べ替え"')
    passed("songs of a playlist are moved with Y")
    pad("+back", "+start")
    assert_clean(process, "browse")
    for folder in ("00a", "00b"):
        shutil.rmtree(MUSIC / folder)


def browsing():
    browse({p.relative_to(MUSIC).as_posix() for p in MUSIC.rglob("*") if p.is_file()})


def change_song():
    """L2 and R2, from whichever page is open."""
    def at(position, state="play"):
        wait_for(lambda: (status().get("song"), status()["state"]) == (position, state), f"song {position}, {state}", 10)

    for folder in ("盤A", "盤B", "盤A"):
        mpd(f'add "{folder}/01.flac"')
    press("lefttrigger", "righttrigger")
    assert status()["state"] == "stop"  # Nothing to change, and no error either.
    mpd("play 0")
    press("righttrigger")
    at("1")
    pad("+righttrigger")
    at("2")
    time.sleep(1)
    at("2")  # Holding it down changes one song only.
    pad("-righttrigger")

    # L2 goes back a song only within the first three seconds of one.
    def restarted(position):
        at(position)
        assert float(status()["elapsed"]) < 3, status()

    mpd("play 2")
    press("lefttrigger")
    at("1")
    mpd("seekcur 2")
    press("lefttrigger")
    at("0")
    mpd("play 1")
    mpd("seekcur 4")
    press("lefttrigger")
    restarted("1")
    press("lefttrigger")
    at("0")
    mpd("play 1")
    mpd("seekcur 10")
    mpd("pause 1")
    press("lefttrigger")
    restarted("1")
    passed("L2 restarts the song after three seconds")

    blank()
    pad("-back")
    press("righttrigger")
    assert lit()
    at("1")
    press("righttrigger")
    at("2")
    press("start")
    at("2", "pause")
    press("lefttrigger")
    at("1")
    press("righttrigger", "righttrigger")
    wait_for(lambda: status()["state"] == "stop", "stop after the last song", 10)
    mpd("clear")
    passed("L2 and R2 change the song")


def screenshot(name):
    run("import", "-window", "root", WORK / f"{name}.png")


def launch():
    # The screen would go dark by itself during the long waits of the tests.
    choices = PORT / "conf/layout.ui"
    # Without settings of its own, the launcher copies those of the version named gkdmusic.
    old = PORTS / "gkdmusic/conf"
    fresh = not choices.parent.exists()
    if fresh:
        old.mkdir(parents=True, exist_ok=True)
        (old / "layout.ui").write_text("screen-off=0\n")
    elif not choices.exists():
        choices.write_text("screen-off=0\n")
    process = subprocess.Popen(["bash", str(PORTS / "MX5K Music Player.sh")], start_new_session=True)
    wait_for(sockets, "MPD socket")
    if fresh:
        assert "screen-off=0" in choices.read_text(), "settings of gkdmusic copied"
        shutil.rmtree(old.parent)
    wait_for(lambda: "gkd-dap-ui.real" in processes(), "player process")
    wait_for(lambda: "updating_db" not in status(), "library update")
    # The window reads the pad only after its first frame.
    window = wait_for(lambda: subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "GKD-DAP"],
                                             capture_output=True, text=True).stdout.split(), "window")
    # There is no window manager to give it the focus, without which the player ignores the pad.
    run("xdotool", "windowfocus", "--sync", window[-1])
    time.sleep(3)
    return process


def restarted(before):
    """After a folder was chosen in Settings, the launcher has started everything again. before is
    the player's process from before the button, as the new one may be there already."""
    wait_for(lambda: "Player exit code: 3" in (PORT / "log-old.txt").read_text(errors="replace")
             if (PORT / "log-old.txt").exists() else False, "restart")
    wait_for(lambda: processes().get("gkd-dap-ui.real") not in (None, before) and sockets(), "player again")
    wait_for(lambda: "updating_db" not in status(), "library update")
    window = wait_for(lambda: subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "GKD-DAP"],
                                             capture_output=True, text=True).stdout.split(), "window")
    run("xdotool", "windowfocus", "--sync", window[-1])
    time.sleep(3)


def processes():
    found = {}
    for entry in Path("/proc").iterdir():
        if entry.name.isdigit():
            try:
                words = (entry / "cmdline").read_bytes().split(b"\0")
            except OSError:
                continue
            for word in words[:12]:
                if word.endswith(b".real"):
                    found[Path(word.decode()).name] = int(entry.name)
    return found


def assert_clean(process, label):
    process.wait(timeout=30)
    assert not processes(), (label, processes())
    assert not glob.glob("/tmp/mx5kmusic*"), glob.glob("/tmp/mx5kmusic*")
    log = (PORT / "log.txt").read_text()
    shutil.copyfile(PORT / "log.txt", WORK / f"log-{label}.txt")
    assert "did not stop in time" not in log, log
    passed(label)


def main():
    install()
    run("convert", "-size", "500x500", "gradient:teal-navy", WORK / "cover.jpg")
    for i, (ext, codec) in enumerate(FORMATS.items()):
        tone(MUSIC / f"形式/{i:02d} 音 {ext}.{ext}", 330 + 40 * i, *codec, title=f"試験音 {ext}", album="形式の試験",
             art=WORK / "cover.jpg" if ext == "mp3" else None)
    for folder, frequency in (("盤A", 500), ("盤B", 600)):
        tone(MUSIC / folder / "01.flac", frequency, "-c:a", "flac", title=f"同名アルバム {folder}", album="Best",
             art=WORK / "cover.jpg" if folder == "盤A" else None)
    before = {p: (p.stat().st_mtime_ns, p.read_bytes()) for p in MUSIC.rglob("*") if p.is_file()}

    (XDG / "pulse").mkdir(parents=True)
    XDG.chmod(0o700)
    (WORK / "share").mkdir()
    (WORK / "share/PortMaster").symlink_to(PORTS / "PortMaster")
    os.environ.update(XDG_RUNTIME_DIR=str(XDG), XDG_DATA_HOME=str(WORK / "share"), DISPLAY=":99",
                      SDL_VIDEODRIVER="x11", PULSE_SERVER=f"unix:{XDG}/pulse/native",
                      GKDMUSIC_BACKLIGHT_ROOT=str(LIGHT.parent.parent),
                      # A firmware may export library paths that do not suit the port.
                      LD_LIBRARY_PATH="/nonexistent")
    LIGHT.parent.mkdir(parents=True)
    LIGHT.write_text("0\n")
    Path(os.environ["HOME"]).mkdir(exist_ok=True)
    helpers = [
        subprocess.Popen(["Xvfb", ":99", "-screen", "0", "1600x1440x24", "-noreset"], stderr=subprocess.DEVNULL),
        subprocess.Popen(["pulseaudio", "-n", "--exit-idle-time=-1", "--use-pid-file=no", "--disable-shm=yes",
                          "-L", "module-null-sink sink_name=test rate=44100",
                          "-L", f"module-native-protocol-unix auth-anonymous=1 socket={XDG}/pulse/native"],
                         stderr=(WORK / "pulse.log").open("w"))]
    try:
        wait_for((XDG / "pulse/native").exists, "sound server")
        for part in sys.argv[1:] or PARTS:
            PARTS[part]()
    finally:
        if (PORT / "log.txt").exists():
            shutil.copyfile(PORT / "log.txt", WORK / "log-last.txt")
        for helper in helpers:
            helper.terminate()
    after = {p: (p.stat().st_mtime_ns, p.read_bytes()) for p in before}
    assert before == after
    passed("music files were not modified")
    print("ALL PASSED")


def scenarios():
    names = {p.relative_to(MUSIC).as_posix() for p in MUSIC.rglob("*") if p.is_file()}

    # First start: nothing plays by itself and every file is indexed.
    process = launch()
    assert files() == names, files() ^ names
    assert status()["state"] == "stop" and status()["playlistlength"] == "0"
    assert level() < 1
    screenshot("01-first-start")
    passed("first start is silent and indexes all files")

    # Select a song with the gamepad: Library > All tracks > first row. A is SDL's south button.
    press("rightshoulder", "dpdown", "a")
    screenshot("02-all-tracks")
    press("a")
    wait_for(lambda: status()["state"] == "play", "playback from the gamepad")
    assert wait_for(lambda: level() > 500, "audible output")
    time.sleep(1.5)
    screenshot("03-now-playing")
    passed("gamepad selection plays audible sound")

    # START alone pauses, and a released SELECT does not turn it into an exit.
    press("start")
    wait_for(lambda: status()["state"] == "pause", "pause")
    press("back", "start")
    wait_for(lambda: status()["state"] == "play", "resume")
    assert process.poll() is None
    passed("START toggles playback")

    for uri in sorted(n for n in names if n.startswith("形式/")):
        mpd("clear")
        mpd(f'add "{uri}"')
        mpd("play")
        wait_for(lambda: float(status().get("elapsed", 0)) > 1, uri)
        assert "error" not in status(), status()
        assert level() > 500, uri
        if not uri.endswith((".aac", ".wav", ".aiff")):  # These hold no reliable tags.
            assert status("currentsong")["Artist"] == "試験の音", status("currentsong")
    mpd("clear")
    passed("formats decode: " + ", ".join(FORMATS))

    picture = "形式/01 音 mp3.mp3"
    with socket.socket(socket.AF_UNIX) as link:
        link.connect(sockets()[0])
        link.recv(100)
        link.sendall(f'readpicture "{picture}" 0\n'.encode())
        assert link.recv(100).startswith(b"size: "), "embedded MP3 cover"
    passed("embedded MP3 cover is readable")

    # Same album title in two folders stays two albums.
    press("rightshoulder", "b", "dpdown", "a")
    screenshot("04-albums")
    stored = PORT / "conf/thumbnails"
    wait_for(lambda: list(stored.glob("*.art")), "stored thumbnail")
    assert not list(stored.glob("*.new"))
    assert all(p.read_bytes()[8:10] == b"\xff\xd8" and p.stat().st_size < 20000 for p in stored.glob("*.art"))
    passed("thumbnails are stored")

    # Settings > library update starts one update job.
    press("rightshoulder", "rightshoulder", *["dpdown"] * 6)
    screenshot("05-settings")
    job = int(status("update")["updating_db"])
    wait_for(lambda: "updating_db" not in status(), "first update job")
    press("a")
    wait_for(lambda: "updating_db" not in status(), "update job from the gamepad")
    assert int(status("update")["updating_db"]) == job + 2
    passed("library update from Settings")

    # Language and buttons are three rows above. Each choice acts at once and is stored.
    choices = PORT / "conf/layout.ui"

    def chosen(swapped, language, off=0):
        wait_for(lambda: choices.exists() and
                 choices.read_text() == f"swap-ab={swapped}\nlanguage={language}\nscreen-off={off}\nfine-volume=1\n",
                 f"swap {swapped}, {language}, screen off {off}", 5)

    press("dpup", "dpup", "a")
    chosen(0, "en")
    screenshot("05-settings-english")
    press("dpup", "a")
    chosen(1, "en")
    press("a")  # Goes back now, which does nothing here.
    time.sleep(1)
    chosen(1, "en")
    screenshot("05-settings-swapped")
    # Holding the button that now goes back shows Now Playing, one page before Settings.
    pad("+a")
    time.sleep(1)
    pad("-a")
    # X and Y have changed places too: holding X marks the song, and Y tells about it.
    stored = CONF / "favorites"

    def marked():
        return stored.exists() and "盤B/01.flac".encode().hex() in stored.read_text()

    mpd('add "盤B/01.flac"')
    mpd("play")
    wait_for(lambda: status()["state"] == "play", "playback before the swapped buttons")
    time.sleep(1)
    for state in (True, False):
        assert marked() != state
        pad("+x")
        time.sleep(1)
        pad("-x")
        wait_for(lambda: marked() == state, f"favorite {state} with the swapped button", 5)
    assert status()["state"] == "play"
    screenshot("05-playing-swapped")
    press("y")
    screenshot("05-info-swapped")
    press("y")
    assert status()["state"] == "play", "no button stops the music by itself any more"
    mpd("stop")
    press("leftshoulder", "leftshoulder", "x")
    screenshot("05-queue-menu-swapped")
    press("a", "rightshoulder", "b")
    chosen(0, "en")
    mpd("clear")
    press("dpdown", "a")
    chosen(0, "ja")
    passed("language and swapped buttons from Settings")

    # The next row chooses how long the screen stays lit without a button.
    press("dpdown", "a")
    chosen(0, "ja", 30)
    time.sleep(25)
    assert lit(), "the screen went dark too early"
    wait_for(lambda: not lit(), "screen off by itself", 10)
    press("a")
    assert lit(), "a button lights the screen again"
    time.sleep(1)
    chosen(0, "ja", 30)  # The waking press did nothing else.
    press("a", "a", "a", "a")
    chosen(0, "ja", 0)
    passed("screen off after a time without buttons")

    # Files added or removed while the player runs are noticed on their own.
    shutil.copyfile(MUSIC / "盤A/01.flac", MUSIC / "盤A/02.flac")
    wait_for(lambda: "盤A/02.flac" in files(), "new file in library")
    (MUSIC / "盤A/02.flac").unlink()
    wait_for(lambda: files() == names, "removed file")
    passed("library follows file changes")

    album_playback(names)
    change_song()

    # Leave while playing; MPD must stop too, and the next start must not make sound.
    mpd('add "盤B/01.flac"')
    mpd("play")
    wait_for(lambda: level() > 500, "sound before exit")
    mpd("repeat 1")
    screen_off()
    mpd("repeat 0")
    blank()
    pad("+start")  # SELECT is still held, so this leaves the app.
    assert_clean(process, "exit-select-start")
    assert lit() and level() < 1

    process = launch()
    state = status()
    assert state["state"] == "pause" and state["playlistlength"] == "1", state
    assert level() < 1
    passed("restart restores the queue paused")
    mpd("seekcur 0")  # The restored position may be the last moment of the song.
    press("a")  # The button to play is chosen from the start.
    wait_for(lambda: level() > 500, "resume after restart")

    # The firmware's quit hotkey signals every program of the port at once.
    blank()
    for pid in processes().values():
        os.kill(pid, signal.SIGTERM)
    assert_clean(process, "exit-firmware-hotkey")
    assert lit()

    process = launch()
    process.terminate()
    assert_clean(process, "exit-launcher-terminated")

    # A player that dies with the screen off must not leave it dark.
    process = launch()
    blank()
    os.kill(processes()["gkd-dap-ui.real"], signal.SIGKILL)
    assert_clean(process, "player-killed-while-dark")
    assert lit()

    # A killed launcher leaves MPD behind; the next start replaces it.
    process = launch()
    mpd("seekcur 0")
    press("start")
    wait_for(lambda: status()["state"] == "play", "playback before the kill")
    orphan = processes()["mpd.real"]
    process.kill()
    process.wait()
    os.kill(processes()["gkd-dap-ui.real"], signal.SIGKILL)
    for folder in glob.glob("/tmp/mx5kmusic.*"):
        shutil.rmtree(folder)
    process = launch()
    assert processes()["mpd.real"] != orphan and not Path(f"/proc/{orphan}").exists()
    passed("leftover MPD is replaced")

    # Settings > last row leaves the app.
    press("leftshoulder", *["dpdown"] * 10, "a")
    assert_clean(process, "exit-settings")

    # A missing card keeps the library.
    (WORK / "roms/away").mkdir()
    MUSIC.rename(WORK / "roms/away/music")
    choices.write_text("swap-ab=1\nlanguage=en\nscreen-off=0\n")
    process = launch()
    screenshot("07-english")
    press("leftshoulder", *["dpdown"] * 3, "b")
    chosen(0, "en")
    press("dpdown", "a")
    chosen(0, "ja")
    passed("language and swapped buttons are kept")
    pad("+back", "+start")
    assert_clean(process, "missing-music-folder")
    (WORK / "roms/away/music").rename(MUSIC)

    # config.ini as Windows editors save it.
    (WORK / "別の 音楽").mkdir()
    shutil.copyfile(MUSIC / "盤A/01.flac", WORK / "別の 音楽/曲.flac")
    (CONF / "config.ini").write_bytes(f"# 設定\r\nMUSIC_DIR = {WORK}/別の 音楽  \r\n".encode())
    process = launch()
    assert files() == {"曲.flac"}, files()
    pad("+back", "+guide", "+start")
    assert_clean(process, "custom-music-folder")
    (CONF / "config.ini").unlink()


def plumos():
    """plumOS for the GKD Pixel2: no sound server, SDL2 only on the library path that the
    firmware sets, a directory that holds just the ports, and a panel turned by 90 degrees."""
    triplet = "aarch64-linux-gnu"
    libs, card, content = WORK / "firmware-lib", WORK / "card", WORK / "run/content"
    for folder in (libs, card / "Music", content, WORK / "no-pulse"):
        folder.mkdir(parents=True)
    (content / "ports").symlink_to(PORTS)
    (PORTS / "PortMaster/control.txt").write_text('directory="work/run/content"\nCFW_NAME="plumOS"\n')
    # Ubuntu's SDL2 wants a libpulse to start with; calling anything in this one is fatal.
    names = subprocess.run([f"{triplet}-nm", "-D", "--defined-only", f"/usr/lib/{triplet}/libpulse.so.0"],
                           check=True, capture_output=True, text=True).stdout.split("\n")
    calls = {row.split()[2].split("@")[0] for row in names if len(row.split()) == 3 and row.split()[1] == "T"}
    (WORK / "stub.c").write_text("void abort(void);\n" + "".join(f"void {c}(void) {{ abort(); }}\n" for c in sorted(calls)))
    run(f"{triplet}-gcc-12", "-shared", "-fPIC", "-fno-builtin", "-Wl,-soname,libpulse.so.0", WORK / "stub.c", "-o", libs / "libpulse.so.0")
    run(f"{triplet}-gcc-12", "-shared", "-fPIC", "-O1", "-Wall", "-I/usr/include/SDL2", f"-I/usr/include/{triplet}/SDL2",
        "/port/tests/rotate.c", "-o", WORK / "rotate.so", "-lSDL2")
    # For MPD the library is unusable, which is as good as missing.
    (WORK / "no-pulse/libpulse.so.0").write_bytes(b"")
    for name, extra in (("mpd", f"-E LD_LIBRARY_PATH={WORK}/no-pulse"),
                        ("gkd-dap-ui", f"-E LD_PRELOAD={WORK}/pad.so:{WORK}/rotate.so -E TEST_PAD={PAD}")):
        (PORT / "bin" / name).write_text(
            f'#!/bin/sh\necho "$LD_LIBRARY_PATH" > {WORK}/path-{name}\n'
            f'exec qemu-aarch64-static -L {WORK}/qemu {extra} "$0.real" "$@"\n')
    sound = WORK / "alsa.raw"
    (WORK / "alsa-lib").mkdir()
    run(f"{triplet}-gcc-12", "-shared", "-fPIC", "-O1", "-Wall", "-DPIC", "/port/tests/strict_pcm.c", "-o",
        WORK / "alsa-lib/libasound_module_pcm_strict.so", "-lasound")
    (WORK / "asound.conf").write_text("pcm.plumos_output { type plug slave.pcm { type strict } }\n")

    # Devices as the kernel lists them, and the firmware's tool for the USB port.
    system = WORK / "fake-system"
    internal, usb = system / "proc/asound/card0", system / "proc/asound/card1"
    for folder in (internal / "pcm0p/sub0", system / "dev/snd", system / "sys/class/extcon/extcon1/cable.0",
                   system / "sys/class/extcon/extcon1/cable.1", WORK / "usb"):
        folder.mkdir(parents=True)
    (system / "dev/snd/pcmC0D0p").touch()
    (system / "proc/asound/cards").write_text(
        " 0 [rockchiprk817  ]: simple-card - rockchip,rk817\n 1 [DAC            ]: USB-Audio - Test DAC\n")
    params, headphones, volume = internal / "pcm0p/sub0/hw_params", system / "sys/class/extcon/extcon1/cable.1/state", WORK / "volume"
    params.write_text("closed\n")
    for cable, name in (("cable.0", "MICROPHONE"), ("cable.1", "HEADPHONE")):
        (system / "sys/class/extcon/extcon1" / cable / "name").write_text(name + "\n")
    headphones.write_text("0\n")  # As on the Pixel2, where the driver never changes it.
    memory = system / "dev/mem"

    def plugged(yes):
        """The other pins of the chip are high, to show that only this one counts."""
        with memory.open("r+b" if memory.exists() else "wb") as file:
            file.truncate(0xff261000)
            file.seek(0xff260050)
            file.write((0xffffffff if yes else 0xffffffff ^ 1 << 22).to_bytes(4, "little"))

    plugged(True)
    os.environ["GKDMUSIC_HEADPHONE_PIN"] = "gpio2:22@ff260050"
    volume.write_text("8\n")
    mode, calls = WORK / "usb/mode", WORK / "usb/calls"
    mode.write_text("otg\n")
    calls.touch()
    tool = WORK / "usb/tool"
    tool.write_text(f"""#!/bin/sh
echo "$1" >> {calls}
case "$1" in
  probe) [ -e {WORK}/usb/attached ] && echo host > {mode} ;;
  release-if-idle) [ -e {WORK}/usb/attached ] || echo otg > {mode} ;;
  release) echo otg > {mode} ;;
esac
""")
    tool.chmod(0o755)
    keys = WORK / "volume-keys"  # Stands in for the input device of the volume buttons.
    os.mkfifo(keys)
    os.environ.update(GKDMUSIC_VOLUME_KEYS=str(keys))
    os.environ.update(GKDMUSIC_SOUND_ROOT=str(system), GKDMUSIC_VOLUME_FILE=str(volume), GKDMUSIC_USB_HOST=str(tool),
                      GKDMUSIC_USB_MODE=str(mode), GKDMUSIC_USB_LOCK=str(WORK / "usb/lock"),
                      STRICT_PCM_FILE=str(sound), ALSA_PLUGIN_DIR=str(WORK / "alsa-lib"))

    def plug_dac():
        (WORK / "usb/attached").touch()
        usb.mkdir()
        (usb / "usbid").write_text("1234:5678\n")
        (system / "dev/snd/pcmC1D0p").touch()

    def pull_dac():
        (WORK / "usb/attached").unlink()
        (system / "dev/snd/pcmC1D0p").unlink()
        shutil.rmtree(usb)

    def turned(name):
        screenshot(name + "-panel")
        run("convert", WORK / f"{name}-panel.png", "-crop", "480x640+0+0", "+repage", "-rotate", "90", WORK / f"{name}.png")

    def playing(song):
        wait_for(lambda: (status().get("song"), status()["state"]) == (song, "play"), f"song {song} plays", 10)
        size = sound.stat().st_size
        wait_for(lambda: sound.stat().st_size > size + 100000, f"sound of song {song}", 10)
        assert "error" not in status() and status()["state"] == "play", status()
    os.environ.update(XDG_RUNTIME_DIR=str(WORK / "nothing"), PLUMOS_SDCARD_ROOT=str(card), AUDIODEV="plumos_output",
                      ALSA_CONFIG_PATH=str(WORK / "asound.conf"), LD_LIBRARY_PATH=str(libs))

    # The card's own Music folder is empty, so the one beside the ports is used.
    process = launch()
    assert "曲.flac" not in files() and "盤A/01.flac" in files(), files()
    for name in ("mpd", "gkd-dap-ui"):
        assert (WORK / f"path-{name}").read_text().strip() == str(libs)
    mpd('add "盤A/01.flac"')
    press("start")
    wait_for(lambda: sound.exists() and sound.stat().st_size > 400000, "ALSA output")
    mpd("stop")
    data = array.array("h", sound.read_bytes()[:400000])
    assert math.sqrt(sum(x * x for x in data) / len(data)) > 500 and "error" not in status(), status()
    passed("plumos: sound without a sound server")

    # The player turns MPD's volume. The system's 8 of 20 is -8 dB, nearest to -7.2 dB.
    def mpd_volume(value):
        wait_for(lambda: status().get("volume") == str(value), f"MPD volume {value}", 5)

    def key(way, *values):
        """Events of the volume buttons, as the kernel gives them on arm64."""
        fifo = os.open(keys, os.O_WRONLY | os.O_NONBLOCK)
        os.write(fifo, b"".join(struct.pack("<qqHHi", 0, 0, 1, 115 if way > 0 else 114, v) for v in values))
        os.close(fifo)

    def button(way, times=1):
        """The player counts the press; the firmware's service also changes the file."""
        for _ in range(times):
            key(way, 1, 0)  # Together, or a pause of a busy computer would make it a held button.
            volume.write_text(f"{min(20, max(0, int(volume.read_text()) + way))}\n")
            time.sleep(0.2)

    mpd_volume(88)
    assert volume.read_text() == "20\n", volume.read_text()

    # Changing songs, seeking and choosing another song all interrupt the device.
    mpd("clear")
    for folder in ("盤A", "盤B", "盤A"):
        mpd(f'add "{folder}/01.flac"')
    mpd("play 0")
    playing("0")
    press("righttrigger")
    playing("1")
    press("righttrigger")
    playing("2")
    press("lefttrigger")
    playing("1")
    mpd("seekcur 5")
    playing("1")
    passed("plumos: L2 and R2 keep playing")

    def loudness():
        time.sleep(1.5)  # What waits in the buffers still has the old volume.
        size = sound.stat().st_size
        wait_for(lambda: sound.stat().st_size > size + 100000, "sound to measure", 10)
        data = array.array("h", sound.read_bytes()[size:size + 100000])
        return math.sqrt(sum(x * x for x in data) / len(data))

    def exact(percent):
        """What reaches the device is the song times the volume, rounded once, with no noise added."""
        factor = int(10 ** ((percent - 100) * 0.03) * 1024 + 0.5)
        for _ in range(3):  # A busy computer may still be playing the old volume, or the song before.
            time.sleep(1.5)
            size = sound.stat().st_size // 4 * 4 + 4
            wait_for(lambda: sound.stat().st_size > size + 8000, "sound to compare", 10)
            block = sound.read_bytes()[size:size + 8000]
            song = status("currentsong")["file"]
            decoded = array.array("h", subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", MUSIC / song,
                                                       "-f", "s16le", "-"], capture_output=True, check=True).stdout)
            expected = array.array("h", ((x * factor + 512) >> 10 for x in decoded)).tobytes()
            if block in expected:
                return
        raise AssertionError(f"the sound at {percent}% is not the song times {factor}/1024")

    # Ten steps down are 18 dB. The system's own volume stays at full, where it changes nothing.
    def at_full():
        wait_for(lambda: volume.read_text() == "20\n", "system volume at full", 5)

    loud = loudness()
    button(-1, 10)
    mpd_volume(58)
    ratio = loudness() / loud
    print(f"ten steps down: {20 * math.log10(ratio):.1f} dB")
    assert 0.10 < ratio < 0.16, ratio
    at_full()
    button(+1, 14)
    mpd_volume(100)
    at_full()
    exact(100)
    button(-1)
    mpd_volume(97)
    at_full()
    exact(97)
    button(-1, 3)
    mpd_volume(88)
    # Holding a button goes on, after a pause, as the firmware's service does.
    key(-1, 1)
    time.sleep(1)
    key(-1, 0)
    time.sleep(0.5)
    held = int(status()["volume"])
    assert 88 - 3 * 9 <= held <= 88 - 3 * 3, held
    button(+1, (88 - held) // 3)
    mpd_volume(88)
    at_full()
    playing(status()["song"])
    passed("plumos: volume in steps of 1.8 dB")

    mpd("repeat 1")
    params.write_text("access: RW_INTERLEAVED\nformat: S16_LE\nrate: 44100 (44100/1)\n")
    time.sleep(1)
    turned("07-plumos-headphones")
    pulled = time.monotonic()
    plugged(False)
    while status()["state"] != "pause":
        assert time.monotonic() - pulled < 5, "pause when the headphones are pulled"
        time.sleep(0.002)
    delay = time.monotonic() - pulled
    print(f"paused {delay * 1000:.0f} ms after the headphones were pulled")
    assert delay < 0.15, delay
    paused_song = status()["song"]
    params.write_text("closed\n")
    button(-1, 5)
    time.sleep(1)
    turned("08-plumos-pulled")
    time.sleep(1)
    plugged(True)
    time.sleep(1)
    assert status()["state"] == "pause", "putting them in again must not start the music"
    press("start")
    playing(paused_song)
    passed("plumos: pulling the headphones pauses")

    # The speaker was turned five steps down, the headphones were left at 88.
    mpd_volume(88)
    plugged(False)
    mpd_volume(73)
    assert status()["state"] == "pause"
    button(+1, 2)
    mpd_volume(79)
    mpd("play 1")
    playing("1")
    plugged(True)
    mpd_volume(88)
    time.sleep(1)
    playing("1")
    kept = PORT / "conf/volumes"
    wait_for(lambda: kept.exists() and kept.read_text() == "levels 23 26 system 8 8\n", "stored volumes", 10)
    passed("plumos: speaker and headphones keep their own volume")

    # Holding B leads to Now Playing from anywhere; a short press is still "back".
    def hold_b():
        pad("+b")
        time.sleep(1)  # pad() takes half a second itself.
        pad("-b")

    def page(name, expected):
        """The tab with the light line below it."""
        turned(name)
        colours = [run("convert", WORK / f"{name}.png", "-format", f"%[hex:u.p{{{12 + 155 * i + 70},42}}]", "info:",
                       capture_output=True, text=True).stdout[:6] for i in range(4)]
        assert [c == "6ADDC2" or c == max(colours) for c in colours].index(True) == expected, (name, colours)

    press("leftshoulder", "leftshoulder")
    page("11-queue", 2)
    press("y")
    hold_b()
    page("12-held-b-in-menu", 0)
    press("rightshoulder", *["dpup"] * 12, "dpdown", "dpdown", "a", "a", "b")
    page("13-short-b", 1)
    hold_b()
    page("14-held-b-in-library", 0)
    hold_b()
    page("15-held-b-on-playing", 0)
    passed("plumos: holding B shows Now Playing")

    # On Now Playing, down from the buttons goes nowhere, and up only to the position and back.
    # Next or the position would not pause and play again.
    press("dpdown", "dpdown", "a")
    wait_for(lambda: status()["state"] == "pause", "pause from the play button")
    press("dpup", "dpleft", "dpdown", "a")
    wait_for(lambda: status()["state"] == "play", "play from the play button again")
    passed("plumos: up and down on Now Playing")

    # Settings, volume row: the system's own volume, with MPD at full; then the fine steps again.
    choices = PORT / "conf/layout.ui"
    press("leftshoulder", *["dpup"] * 10, "dpdown", "dpdown", "a")
    mpd_volume(100)
    wait_for(lambda: volume.read_text() == "8\n", "system volume of the headphones", 5)
    wait_for(lambda: "fine-volume=0" in choices.read_text(), "system volume stored", 5)
    turned("17-plumos-system-volume")
    button(-1)
    time.sleep(1)
    assert status()["volume"] == "100" and volume.read_text() == "7\n", (status()["volume"], volume.read_text())
    # Back to the software volume, the system mutes for a second what MPD made at full.
    pad("+a", "-a")
    seen = set()
    began = time.monotonic()
    while volume.read_text() != "20\n" and time.monotonic() - began < 5:
        seen.add(volume.read_text())
        time.sleep(0.01)
    assert "0\n" in seen and volume.read_text() == "20\n", (seen, volume.read_text())
    mpd_volume(88)
    wait_for(lambda: "fine-volume=1" in choices.read_text(), "fine volume stored", 5)
    wait_for(lambda: kept.read_text() == "levels 23 26 system 8 7\n", "both volumes stored", 10)
    press("rightshoulder")
    passed("plumos: system volume chosen in Settings")

    # Holding down runs to the last row of Settings; library update is four above it.
    press("leftshoulder")
    for way in ("dpup", "dpdown"):
        pad("+" + way)
        time.sleep(2.5)
        pad("-" + way)
    turned("16-held-down")
    job = int(status("update")["updating_db"])
    wait_for(lambda: "updating_db" not in status(), "update job")
    press(*["dpup"] * 4, "a")
    wait_for(lambda: "updating_db" not in status(), "update job after holding down")
    assert int(status("update")["updating_db"]) == job + 2
    time.sleep(1)
    press("rightshoulder")
    passed("plumos: holding up or down goes on through a list")

    # The USB port is left alone until the user asks for a DAC in Settings.
    assert not calls.read_text() and mode.read_text() == "otg\n"
    press("leftshoulder", *["dpup"] * 8, "a")
    wait_for(lambda: calls.read_text().split() == ["probe"], "search from Settings")
    time.sleep(3)
    turned("09-plumos-no-dac")
    (WORK / "usb/attached").touch()
    mpd("play 1")
    press("a")
    wait_for(lambda: mode.read_text() == "host\n", "USB port turned round")
    plug_dac()
    time.sleep(2)
    playing("1")
    turned("10-plumos-dac")
    plugged(False)
    time.sleep(1)
    assert status()["state"] == "play", "the socket is not in use with a DAC"
    pull_dac()
    wait_for(lambda: status()["state"] == "pause", "pause when the DAC is pulled", 5)
    wait_for(lambda: mode.read_text() == "otg\n", "USB port given back")
    passed("plumos: USB DAC found, used and pulled")
    mpd("repeat 0")
    plug_dac()
    press("a")
    wait_for(lambda: mode.read_text() == "host\n", "USB port turned round again")
    time.sleep(2)
    pad("+back", "+start")
    assert_clean(process, "plumos-exit")
    assert mode.read_text() == "otg\n" and calls.read_text().split()[-1] == "release"
    pull_dac()

    shutil.copyfile(MUSIC / "盤B/01.flac", card / "Music/カード.flac")
    # The system's own volume is given back; the player's come again with the next start.
    assert kept.read_text() == "levels 23 26 system 8 7\n" and volume.read_text() == "8\n", (kept.read_text(), volume.read_text())
    # Without the input device of the buttons, the file is kept a step below full.
    del os.environ["GKDMUSIC_VOLUME_KEYS"]
    plugged(True)
    process = launch()
    mpd_volume(88)
    assert volume.read_text() == "19\n", volume.read_text()
    volume.write_text("18\n")
    mpd_volume(85)
    assert volume.read_text() == "19\n", volume.read_text()
    assert files() == {"カード.flac"}, files()
    pad("+back", "+start")
    assert_clean(process, "plumos-music-folder")


def zyperos():
    """ZyperOS keeps music at the top of the card; the ports and other folders are in Roms."""
    (PORTS / "PortMaster/control.txt").write_text('directory="work/roms"\nCFW_NAME="ZyperOS"\n')
    card = WORK / "zyperos-card"
    os.environ["GKDMUSIC_CARD"] = str(card)

    def library(label, expected):
        process = launch()
        found = files()
        pad("+back", "+start")
        assert_clean(process, label)
        assert found == expected, (label, found)

    # Only what a computer or the firmware leaves there: the folder beside the ports is used.
    (card / "Music/Singles").mkdir(parents=True)
    (card / "Music/Singles/._歌.flac").write_bytes(b"x")
    (card / "Music/readme.txt").write_text("x")
    library("zyperos-roms-music", {p.relative_to(MUSIC).as_posix() for p in MUSIC.rglob("*") if p.is_file()})
    (card / "Music/Singles/._歌.flac").unlink()  # MPD lists any file with the name of a song.
    shutil.copyfile(MUSIC / "盤A/01.flac", card / "Music/Singles/歌.FLAC")
    library("zyperos-card-music", {"Singles/歌.FLAC"})

    # MustardOS (muOS) gives the top of the card; the music may be in ROMS/music there.
    (PORTS / "PortMaster/control.txt").write_text('directory="work/roms"\nCFW_NAME="muOS"\n')
    songs = {p.relative_to(MUSIC).as_posix() for p in MUSIC.rglob("*") if p.is_file()}
    roms = WORK / "roms/ROMS"
    roms.mkdir()
    MUSIC.rename(roms / "music")
    library("muos-roms-music", songs)

    # Settings > Music Folder: open the folders from a place, use one, and go back to automatic.
    other, store = roms / "その他", CONF / "music-folder"
    other.mkdir()
    shutil.copyfile(roms / "music/盤A/01.flac", other / "曲.flac")
    process = launch()
    log = (PORT / "log.txt").read_text()
    places = next(row for row in log.splitlines() if row.startswith("Music folder choices: "))[22:].split(",")

    def row(folder, name):
        return 1 + sorted(p.name for p in folder.iterdir() if p.is_dir() and not p.name.startswith(".")).index(name)

    press("leftshoulder", *["dpdown"] * 7, "a")
    screenshot("58-music-folder-places")
    press(*["dpdown"] * (1 + places.index(str(WORK / "roms"))), "a")
    press(*["dpdown"] * row(WORK / "roms", "ROMS"), "a", "b", "b", "b")
    time.sleep(1)
    assert not store.exists() and "Player exit code" not in (PORT / "log.txt").read_text(), "going back changes nothing"
    press("a", *["dpdown"] * (1 + places.index(str(WORK / "roms"))), "a")
    press(*["dpdown"] * row(WORK / "roms", "ROMS"), "a", *["dpdown"] * row(roms, "その他"), "a")
    screenshot("59-music-folder-open")
    (PORT / "log-old.txt").unlink(missing_ok=True)
    before = processes().get("gkd-dap-ui.real")
    press("a")
    restarted(before)
    assert store.read_text() == f"{other}\n" and f"Music folder: {other}" in (PORT / "log.txt").read_text()
    assert files() == {"曲.flac"}, files()
    passed("music folder chosen in Settings")
    (PORT / "log-old.txt").unlink()
    before = processes().get("gkd-dap-ui.real")
    press("leftshoulder", *["dpdown"] * 7, "a", "a")
    restarted(before)
    assert not store.exists() and files() == songs, files()
    passed("music folder back to automatic")
    pad("+back", "+start")
    assert_clean(process, "muos-music-folder")
    (roms / "music").rename(MUSIC)
    shutil.rmtree(roms)
    (PORTS / "PortMaster/control.txt").write_text('directory="work/roms"\nCFW_NAME="ZyperOS"\n')

    # The GKD Pixel2: the chip is opened directly, and the mixer of the system at 48 kHz
    # when that fails, either at opening or when the format is set.
    triplet = "aarch64-linux-gnu"
    system, sound, config = WORK / "zyperos-system", WORK / "zyperos.raw", CONF / "config.ini"
    rates, memory = Path(f"{sound}.rates"), system / "dev/mem"
    cable = system / "sys/class/extcon/extcon0/cable.0"
    for folder in (WORK / "alsa-lib", cable, memory.parent):
        folder.mkdir(parents=True, exist_ok=True)
    run(f"{triplet}-gcc-12", "-shared", "-fPIC", "-O1", "-Wall", "-DPIC", "/port/tests/strict_pcm.c", "-o",
        WORK / "alsa-lib/libasound_module_pcm_strict.so", "-lasound")
    (WORK / "zyperos-asound.conf").write_text("""
pcm.chip { type plug slave.pcm { type strict } }
pcm.refusing { type plug slave { pcm { type strict } rate 500000 } }
pcm.!default { type plug slave.pcm { type strict mixer true } }
""")
    (WORK / "compatible").write_bytes(b"gamekiddy,gkd-pixel2\0rockchip,rk3326\0")
    (cable / "name").write_text("HEADPHONE\n")
    (cable / "state").write_text("1\n")  # The driver's report, which comes late or never here.

    def plugged(yes):
        with memory.open("r+b" if memory.exists() else "wb") as file:
            file.truncate(0xff261000)
            file.seek(0xff260050)
            file.write((0xffffffff if yes else 0xffffffff ^ 1 << 22).to_bytes(4, "little"))

    plugged(True)
    os.environ.update(GKDMUSIC_COMPATIBLE=str(WORK / "compatible"), GKDMUSIC_SOUND_ROOT=str(system),
                      STRICT_PCM_FILE=str(sound), ALSA_PLUGIN_DIR=str(WORK / "alsa-lib"),
                      ALSA_CONFIG_PATH=str(WORK / "zyperos-asound.conf"), XDG_RUNTIME_DIR=str(WORK / "nothing"))

    def song(rate):
        rates.unlink(missing_ok=True)
        size = sound.stat().st_size if sound.exists() else 0
        mpd("clear")
        mpd('add "Singles/歌.FLAC"')
        mpd("repeat 1")
        press("start")
        wait_for(lambda: sound.exists() and sound.stat().st_size > size + 200000, "sound", 15)
        assert "error" not in status() and status()["state"] == "play", status()
        assert set(rates.read_text().split()) == {rate}, (rate, rates.read_text())

    def scaled(volume, factor):
        """The chip gets the song times factor/1024, and unchanged with headphones."""
        wait_for(lambda: status().get("volume") == str(volume), f"MPD volume {volume}", 5)
        time.sleep(1.5)  # What waits in the buffers still has the old level.
        size = sound.stat().st_size // 4 * 4 + 4
        wait_for(lambda: sound.stat().st_size > size + 8000, "sound to compare", 10)
        block = sound.read_bytes()[size:size + 8000]
        decoded = array.array("h", subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", card / "Music/Singles/歌.FLAC",
                                                   "-f", "s16le", "-"], capture_output=True, check=True).stdout)
        assert any(block) and block in array.array("h", ((x * factor + 512) >> 10 for x in decoded)).tobytes(), volume

    os.environ["GKDMUSIC_CHIP"] = "chip"
    process = launch()
    song("44100")
    scaled(100, 1024)
    passed("zyperos: a song keeps its sample rate")
    time.sleep(1)
    pulled = time.monotonic()
    plugged(False)
    while status()["state"] != "pause":
        assert time.monotonic() - pulled < 5, "pause when the headphones are pulled"
        time.sleep(0.002)
    delay = time.monotonic() - pulled
    print(f"paused {delay * 1000:.0f} ms after the headphones were pulled")
    assert delay < 0.15, delay
    size = sound.stat().st_size
    time.sleep(1)
    tail = sound.read_bytes()[size // 4 * 4 + 44100:]
    assert not any(tail), "silence after the pause"
    press("start")
    wait_for(lambda: status()["state"] == "play", "playing on the speaker", 10)
    scaled(90, 513)
    plugged(True)
    scaled(100, 1024)
    plugged(False)
    wait_for(lambda: status()["state"] == "pause", "second pause", 5)
    passed("zyperos: 6 dB less for the speaker only")
    pad("+back", "+start")
    assert_clean(process, "zyperos-headphones")
    for chip in ("missing", "refusing"):
        os.environ["GKDMUSIC_CHIP"] = chip
        process = launch()
        song("48000")
        pad("+back", "+start")
        assert_clean(process, f"zyperos-chip-{chip}")
    os.environ["GKDMUSIC_CHIP"] = "chip"
    config.write_text("SOUND_DEVICE=default\n")
    process = launch()
    song("48000")
    pad("+back", "+start")
    assert_clean(process, "zyperos-chosen-device")
    config.unlink()


def knulli():
    """KNULLI on the TrimUI Brick: a sound server at 48 kHz, whose place the player takes on the
    chip, buttons named by their place, and a screen that only the system's program turns off."""
    (PORTS / "PortMaster/control.txt").write_text('directory="work/roms"\nCFW_NAME="knulli"\nCFW_VERSION="scarab"\n')
    triplet = "aarch64-linux-gnu"
    system, sound, config, kept = WORK / "knulli", WORK / "knulli.raw", CONF / "config.ini", CONF / "chip-volumes"
    rates, tools, log = Path(f"{sound}.rates"), system / "tools", system / "calls"
    chip, volume, sink = system / "chip", system / "volume", system / "sink"
    dark, saver = system / "var/run/knulli-brightness", system / "var/run/battery-saver"
    cable, remembered = system / "sys/class/extcon/extcon0/cable.0", Path("/tmp/mx5kmusic-chip-volume")
    for folder in (WORK / "alsa-lib", tools, saver, system / "boot/boot", system / "dev/snd", cable):
        folder.mkdir(parents=True)
    (system / "dev/snd/controlC0").touch()
    (system / "boot/boot/knulli.board").write_text("trimui-brick\n")
    (cable / "name").write_text("HEADPHONE\n")
    (cable / "state").write_text("0\n")
    chip.write_text("0\n")
    amplifier = Path(f"{chip}.headphones")
    amplifier.write_text("0\n")
    volume.write_text("15\n")
    speaker = "alsa_output._sys_devices_platform_soc_sndcodec_sound_card0.playback.0.0"
    sink.write_text(speaker + "\n")
    for name, body in {
            "pactl": f'[ "$1" = get-default-sink ] && cat {sink}; [ "$1" = get-sink-volume ] &&'
                     f' echo "Volume: front-left: 9830 / $(cat {volume})% / -49.43 dB,   front-right: 9830 /  99% / 0 dB"; exit 0',
            "aplay": f'cat > /dev/null; [ ! -e {system}/busy ]',
            "amixer": f'case "$*" in "-c 0 cget name=\'digital volume\'") echo "  ; type=INTEGER,access=rw---R--,values=1,min=0,max=63,step=0";'
                      f' echo "  : values=$(cat {chip})" ;; "-q -c 0 cset name=\'digital volume\' "*) echo "$6" > {chip} ;;'
                      f' "-q -c 0 cset name=\'HpSpeaker Switch\' on") echo 1 > {chip}.speaker ;;'
                      f' "-q -c 0 cset name=\'LINEOUT Switch\' on") echo 1 > {chip}.lineout ;; *) exit 1 ;; esac',
            "knulli-audio": f'case "$1" in getSystemVolume) [ -e {system}/silent ] || cat {volume} ;; setSystemVolume) echo "$2" > {volume} ;; esac',
            "knulli-brightness": f'case "$1" in dispoff) echo 60 > {dark} ;; dispon) [ ! -e {system}/stuck ] || sleep 60; rm -f {dark} ;; esac'}.items():
        (tools / name).write_text(f'#!/bin/sh\necho "{name} $*" >> {log}\n{body}\n')
        (tools / name).chmod(0o755)
    run(f"{triplet}-gcc-12", "-shared", "-fPIC", "-O1", "-Wall", "-DPIC", "/port/tests/strict_pcm.c", "-o",
        WORK / "alsa-lib/libasound_module_pcm_strict.so", "-lasound")
    (WORK / "knulli-asound.conf").write_text("pcm.chip { type plug slave.pcm { type strict wide true } }\n")
    keys = WORK / "volume-keys"
    os.mkfifo(keys)
    os.environ.update(PATH=f"{tools}:{os.environ['PATH']}", GKDMUSIC_KNULLI_ROOT=str(system), GKDMUSIC_CHIP="chip",
                      GKDMUSIC_SOUND_ROOT=str(system), GKDMUSIC_VOLUME_KEYS=str(keys), TEST_CHIP=str(chip),
                      GKDMUSIC_BACKLIGHT_ROOT=str(WORK / "nothing"), STRICT_PCM_FILE=str(sound),
                      ALSA_PLUGIN_DIR=str(WORK / "alsa-lib"), ALSA_CONFIG_PATH=str(WORK / "knulli-asound.conf"))
    songs = MUSIC / "00 レート"
    for rate in (44100, 48000, 88200, 96000, 64000):
        tone(songs / f"{rate}.flac", 400, "-c:a", "flac", "-ar", rate, title=str(rate), album="レート",
             seconds=200 if rate == 44100 else 20)

    def chip_at(value):
        wait_for(lambda: chip.read_text() == f"{value}\n", f"chip volume {value}, is {chip.read_text()}", 5)

    def key(*events):
        fifo = os.open(keys, os.O_WRONLY | os.O_NONBLOCK)
        os.write(fifo, b"".join(struct.pack("<qqHHi", 0, 0, 1, code, value) for code, value in events))
        os.close(fifo)
        time.sleep(0.2)

    for name, text in (("thermal/thermal_zone0/type", "cpu_thermal_zone"), ("thermal/thermal_zone0/temp", "54321"),
                       ("power_supply/axp2202-battery/status", "Not charging"), ("power_supply/axp2202-battery/capacity", "87")):
        (system / "sys/class" / name).parent.mkdir(parents=True, exist_ok=True)
        (system / "sys/class" / name).write_text(text + "\n")
    up, down, menu = 115, 114, 0x13c

    # 15% of the system is -49.4 dB, nearest to the player's first step of 43 times 1.16 dB.
    process = launch()
    chip_at(43)
    assert remembered.read_text() == "0\n"
    # The button with A on it is SDL's "b" here. Library > All tracks > first row.
    press("rightshoulder", "dpdown", "b")
    screenshot("30-knulli-tracks")
    press("b")
    wait_for(lambda: status()["state"] == "play", "playback with the A button", 10)
    time.sleep(0.5)
    # Over the information, left and right leave the play button of Now Playing chosen.
    press("y", "dpright", "dpright", "y", "b")
    wait_for(lambda: status()["state"] == "pause", "information with the X button", 5)
    passed("knulli: buttons as they are printed")

    for rate, expected in ((44100, 44100), (48000, 48000), (88200, 44100), (96000, 96000), (64000, 32000)):
        mpd("clear")
        rates.unlink(missing_ok=True)
        size = sound.stat().st_size
        mpd(f'add "{songs.name}/{rate}.flac"')
        mpd("play")
        wait_for(lambda: sound.stat().st_size > size + 200000, "sound", 15)
        assert "error" not in status() and set(rates.read_text().split()) == {str(expected)}, (rate, rates.read_text())
    passed("knulli: sample rates that the chip has")

    mpd("clear")
    mpd(f'add "{songs.name}/44100.flac"')
    mpd("play")
    time.sleep(1.5)
    size = sound.stat().st_size // 4 * 4 + 4
    wait_for(lambda: sound.stat().st_size > size + 8000, "sound to compare", 10)
    block = sound.read_bytes()[size:size + 8000]
    decoded = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", songs / "44100.flac", "-f", "s16le", "-"],
                             capture_output=True, check=True).stdout
    assert any(block) and block in decoded
    passed("knulli: the samples reach the chip unchanged")

    # The chip reads 24 bits from the upper three bytes of the four.
    wide = songs / "24.flac"
    for rate in (48000, 96000):
        mpd("clear")
        tone(wide, 400, "-af", "aformat=dbl,volume=0.7", "-c:a", "flac", "-sample_fmt", "s32", "-ar", rate, title="24",
             album="レート", seconds=20)
        wait_for(lambda: f"{songs.name}/24.flac" in files() and "updating_db" not in status(), "24-bit song", 20)
        rates.unlink(missing_ok=True)
        mpd(f'add "{songs.name}/24.flac"')
        mpd("play")
        wait_for(lambda: rates.exists() and status().get("audio") == f"{rate}:24:2", "24 bits", 10)
        time.sleep(1.5)
        size = sound.stat().st_size
        wait_for(lambda: sound.stat().st_size > size + 16000, "sound to compare", 10)
        decoded = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", wide, "-f", "s32le", "-"],
                                 capture_output=True, check=True).stdout
        data = sound.read_bytes()  # What came before may not end on a whole frame of eight bytes.
        assert any(decoded[1::4]) and any(data[size:size + 16000]), rate
        assert any(data[size + i:size + i + 8000] in decoded for i in range(8)), rate
        mpd("clear")
        wide.unlink()
        wait_for(lambda: f"{songs.name}/24.flac" not in files(), "24-bit song removed", 20)
    mpd(f'add "{songs.name}/44100.flac"')
    mpd("play")
    passed("knulli: 24 bits where the chip reads them")

    key((up, 1), (up, 0))
    chip_at(42)
    key((menu, 1), (up, 1), (up, 0), (menu, 0))  # The brightness.
    time.sleep(0.3)
    chip_at(42)
    key((down, 1), (down, 0))
    key((down, 1), (down, 0))
    chip_at(63)
    for _ in range(10):
        key((up, 1), (up, 0))
    chip_at(30)
    chip.write_text("0\n")  # As after a suspend.
    chip_at(30)
    (cable / "state").write_text("1\n")
    chip_at(43)
    time.sleep(1)  # A plug counts as in after 300 ms.
    assert status()["state"] == "play"
    (cable / "state").write_text("0\n")
    wait_for(lambda: status()["state"] == "pause", "pause when the headphones are pulled", 5)
    chip_at(30)
    wait_for(lambda: kept.exists() and kept.read_text() == "levels 10 1\n", "stored volumes", 5)
    passed("knulli: volume of the chip")

    idle = saver / "mx5kmusic.pause"
    wait_for(lambda: not idle.exists(), "the system may save power while paused", 5)
    press("start")
    wait_for(idle.exists, "the system must not mute the music", 5)
    passed("knulli: power saving waits for the music")

    pad("+back")
    wait_for(dark.exists, "screen off", 5)
    pad("-back")
    assert status()["state"] == "play"
    press("start")
    wait_for(lambda: not dark.exists(), "screen on", 5)
    assert status()["state"] == "play"
    passed("knulli: SELECT held turns the screen off")

    (system / "stuck").touch()
    pad("+back")
    wait_for(dark.exists, "screen off", 5)
    pad("-back")
    press("start", "start")
    wait_for(lambda: status()["state"] == "pause", "buttons although the system's program hangs", 15)
    assert "Screen: dispon did not finish in time" in (PORT / "log.txt").read_text()
    (system / "stuck").unlink()
    dark.unlink()
    press("start")
    wait_for(lambda: status()["state"] == "play", "playback", 5)
    passed("knulli: a screen program that hangs does not stop the player")

    health = (PORT / "health.txt").read_text()
    for part in ("cpu_thermal_zone=54321", "status:Not_charging,capacity:87,", " mpd=", " ui=", " up="):
        assert part in health, (part, health)
    assert len([line for line in health.splitlines() if " up=" in line]) >= 2, health
    passed("knulli: the state of the device is written down")

    # Along the position left and right go on while held; among the buttons they do not.
    mpd("seekcur 0")
    press("dpup")
    pad("+dpright")
    time.sleep(1.5)
    pad("-dpright")
    screenshot("31-knulli-held-right")
    press("b")
    wait_for(lambda: float(status()["elapsed"]) > 45, "held right on the position", 5)
    reached = float(status()["elapsed"])
    pad("+dpleft")
    time.sleep(0.5)
    pad("-dpleft")
    press("b")
    wait_for(lambda: float(status()["elapsed"]) < reached - 15, "held left on the position", 5)
    press("dpdown")  # The play button; next and what follows it are to the right.
    pad("+dpright")
    time.sleep(1)
    pad("-dpright")
    screenshot("32-knulli-one-right")
    press("dpleft", "b")
    wait_for(lambda: status()["state"] == "pause", "one step only among the buttons", 5)
    passed("knulli: holding left or right moves the position")

    # Settings, volume row: how loud headphones may get. KNULLI turns the amplifier too.
    def amplifier_at(value):
        wait_for(lambda: amplifier.read_text() == f"{value}\n", f"amplifier {value}, is {amplifier.read_text()}", 5)

    amplifier.write_text("0\n")
    time.sleep(0.5)
    assert amplifier.read_text() == "0\n", "the speaker is KNULLI's"
    (cable / "state").write_text("1\n")
    amplifier_at(3)
    press("leftshoulder", *["dpup"] * 10, "dpdown", "dpdown", "b", "dpdown", "b")
    amplifier_at(2)
    # Moving through the list changes nothing, and neither does leaving it.
    press("b", "dpdown", "dpdown")
    screenshot("33-knulli-headphone-limit")
    time.sleep(0.5)
    assert amplifier.read_text() == "2\n", amplifier.read_text()
    press("a")
    time.sleep(0.5)
    assert amplifier.read_text() == "2\n", amplifier.read_text()
    screenshot("34-knulli-settings")
    press("b", "dpdown", "b")
    amplifier_at(1)
    amplifier.write_text("3\n")
    amplifier_at(1)
    (cable / "state").write_text("0\n")
    time.sleep(1)
    amplifier.write_text("0\n")
    time.sleep(0.5)
    assert amplifier.read_text() == "0\n", "the speaker is KNULLI's"
    (cable / "state").write_text("1\n")
    amplifier_at(1)
    press("b", "dpdown", "b")
    amplifier_at(0)
    press("b", "dpup", "dpup", "dpup", "b")
    amplifier_at(3)
    press("b", "dpdown", "b")
    amplifier_at(2)
    assert "headphone-boost=1\n" in (CONF / "layout.ui").read_text()
    passed("knulli: headphone limit from Settings")

    press("start")
    pad("+back", "+start")
    assert_clean_knulli(process, "knulli-exit", remembered)
    time.sleep(1)
    left = [entry for entry in Path("/proc").glob("[0-9]*/cmdline") if b"sleep\x0030" in entry.read_bytes()]
    assert not left, left
    assert amplifier.read_text() == "3\n"
    process = launch()
    amplifier_at(2)
    assert "cpu_thermal_zone" in (PORT / "health-old.txt").read_text()
    assert "System: knulli" in (PORT / "log-old.txt").read_text()
    pad("+back", "+start")
    assert_clean_knulli(process, "knulli-headphone-limit-kept", remembered)
    (cable / "state").write_text("0\n")
    assert chip.read_text() == "0\n" and volume.read_text() == "15\n" and not idle.exists()

    # A control that counts the other way; a player that dies leaves nothing dark or quiet.
    chip.write_text("63\n")
    volume.write_text("100\n")
    (system / "silent").touch()  # KNULLI's program for the volume may fail.
    process = launch()
    assert "system volume 100" in (PORT / "log.txt").read_text()
    volume.write_text("35\n")
    chip_at(33)
    pad("+back")
    wait_for(dark.exists, "screen off", 5)
    os.kill(processes()["gkd-dap-ui.real"], signal.SIGKILL)
    assert_clean_knulli(process, "knulli-player-killed", remembered)
    assert not dark.exists() and chip.read_text() == "63\n" and volume.read_text() == "100\n"
    chip.write_text("0\n")

    # Everything else stays with the sound server, and the Xbox layout is left as it is.
    (system / "var/run/ports_xbox_layout.flag").touch()

    def server(label):
        process = launch()
        press("rightshoulder", "dpdown", "a", "a")
        wait_for(lambda: status()["state"] == "play" and level() > 500, label, 15)
        pad("+back", "+start")
        assert_clean_knulli(process, label, remembered)
        assert "Sound: PulseAudio" in (PORT / "log.txt").read_text() and chip.read_text() == "0\n"

    sink.write_text("bluez_output.00_11_22_33_44_55.1\n")
    server("knulli-bluetooth")
    sink.write_text(speaker + "\n")
    (system / "busy").touch()
    server("knulli-chip-busy")
    (system / "busy").unlink()
    config.write_text("SOUND_DEVICE=default\n")
    server("knulli-chosen-device")

    # MustardOS on the same handheld: its sound server stops in the middle of songs, so the player
    # takes the chip there too, and the volume of the server is only read.
    config.unlink()
    (PORTS / "PortMaster/control.txt").write_text('directory="work/roms"\nCFW_NAME="muOS"\n')
    (tools / "wpctl").write_text(f'#!/bin/sh\necho "wpctl $*" >> {log}\necho "Volume: 0.35"\n')
    (tools / "wpctl").chmod(0o755)
    log.write_text("")
    kept.unlink()  # The volumes that the player remembers from KNULLI would come first.
    switch, lineout = Path(f"{chip}.speaker"), Path(f"{chip}.lineout")
    assert not switch.exists() and not lineout.exists(), "KNULLI's speaker is KNULLI's"
    # MustardOS turns the speaker off only when the plug moves; here the headphones are in already.
    # On the TrimUI handhelds it is the line of the amplifier that counts.
    switch.write_text("1\n")
    lineout.write_text("1\n")
    (cable / "state").write_text("1\n")
    line, board = system / "sys/class/gpio/gpio230/value", system / "opt/muos/device/config/board/name"
    for file, content in ((line, "1\n"), (board, "tui-brick")):
        file.parent.mkdir(parents=True)
        file.write_text(content)
    os.environ["GKDMUSIC_MUOS_ROOT"] = str(system)
    process = launch()
    chip_at(24)  # 35% is -27.4 dB, 24 times 1.16 dB.
    # Each of the two switches turns the amplifier on when the sound starts.
    wait_for(lambda: switch.read_text() == lineout.read_text() == "0\n", "speaker off with headphones in at the start", 5)
    wait_for(lambda: line.read_text() == "0\n", "amplifier off with headphones in at the start", 5)
    line.write_text("1\n")  # The system does this when it wakes.
    wait_for(lambda: line.read_text() == "0\n", "amplifier off again after the system turned it on", 5)
    (cable / "state").write_text("0\n")
    wait_for(lambda: switch.read_text() == lineout.read_text() == "1\n", "speaker on without headphones", 5)
    wait_for(lambda: line.read_text() == "1\n", "amplifier on without headphones", 5)
    line.write_text("0\n")  # Without headphones the line is left to the system.
    time.sleep(0.5)
    assert line.read_text() == "0\n", "the player turned the amplifier on by itself"
    line.write_text("1\n")
    passed("muos: the speaker follows the headphones")
    text = (PORT / "log.txt").read_text()
    assert "Sound: ALSA chip" in text and "system volume 35" in text, text
    assert "pactl suspend-sink" in log.read_text(), log.read_text()
    mpd("clear")
    rates.unlink(missing_ok=True)
    size = sound.stat().st_size
    mpd(f'add "{songs.name}/96000.flac"')
    mpd("play")
    wait_for(lambda: sound.stat().st_size > size + 200000, "sound on muOS", 15)
    assert "error" not in status() and rates.read_text().split()[-1] == "96000", rates.read_text()
    passed("muos: the songs reach the chip")
    # After a sleep the chip fails, and MustardOS's sound server holds it for some seconds: the
    # player resumes by itself once the chip is free, and never goes through the server.
    lost, busy, fast = (Path(f"{sound}.{name}") for name in ("lost", "busy", "fast"))
    assert not fast.exists()
    busy.touch()
    lost.touch()
    wait_for(lambda: status()["state"] == "pause" and "error" in status(), "output error on muOS", 15)
    lost.unlink()
    time.sleep(5)
    assert status()["state"] == "pause", status()
    busy.unlink()
    size = sound.stat().st_size
    wait_for(lambda: status()["state"] == "play" and sound.stat().st_size > size + 100000, "resumed by itself", 20)
    assert "Using" not in (PORT / "log.txt").read_text(), (PORT / "log.txt").read_text()
    passed("muos: playing again by itself once the chip is free")
    # With the chip free at once, for songs of both families: the clock is wrong after the sleep.
    for rate in (44100, 48000):
        mpd("clear")
        mpd(f'add "{songs.name}/{rate}.flac"')
        mpd("play")
        wait_for(lambda: status().get("audio", "").startswith(f"{rate}:"), "song before the sleep", 10)
        time.sleep(0.5)
        lost.touch()
        wait_for(lambda: "x" in Path(f"{sound}.clock").read_text(), "sleep", 10)
        lost.unlink()
        size = sound.stat().st_size
        wait_for(lambda: status()["state"] == "play" and sound.stat().st_size > size + 100000, "music after the sleep", 20)
        assert not fast.exists(), f"{rate} Hz with the wrong clock after a sleep"
    passed("muos: the right tempo after a sleep")
    (cable / "state").write_text("1\n")
    wait_for(lambda: line.read_text() == switch.read_text() == lineout.read_text() == "0\n", "speaker off with headphones", 5)
    pad("+back", "+start")
    assert_clean_knulli(process, "muos-chip", remembered)
    assert line.read_text() == "1\n", "the amplifier is left as it was found"
    assert switch.read_text() == lineout.read_text() == "1\n", "the speaker would stay silent"
    (cable / "state").write_text("0\n")
    assert chip.read_text() == "0\n" and "knulli-audio" not in log.read_text(), log.read_text()
    # MustardOS 2606 let go of the chip after about ten seconds.
    (system / "busy").touch()
    threading.Timer(4, (system / "busy").unlink).start()
    process = launch()
    text = (PORT / "log.txt").read_text()
    assert "Sound: ALSA chip" in text and "Sound chip: opened at try" in text, text
    pad("+back", "+start")
    assert_clean_knulli(process, "muos-chip-freed-later", remembered)
    sink.write_text("bluez_output.00_11_22_33_44_55.1\n")
    server("muos-bluetooth")
    sink.write_text(speaker + "\n")
    (system / "busy").touch()
    server("muos-chip-busy")
    (system / "busy").unlink()
    del os.environ["GKDMUSIC_MUOS_ROOT"]
    (tools / "wpctl").unlink()
    shutil.rmtree(songs)


def rocknix():
    """ROCKNIX on the MANGMI AIR X: a gamepad shown as a DualSense, and one remembered volume for
    the system's buttons beside one for each output of the sound server."""
    stored, tools, socket_name = WORK / "system.cfg", WORK / "rocknix-tools", WORK / "port-name"
    identity, menu = Path(f"{PAD}.id"), WORK / "es_input.cfg"
    (PORTS / "PortMaster/control.txt").write_text(f'''directory="work/roms"
CFW_NAME="ROCKNIX"
get_setting() {{ sed -n "s/^$1=//p" {stored}; }}
set_setting() {{ sed -i "/^$1=/d" {stored}; echo "$1=$2" >> {stored}; }}
''')
    # The server of the test has no sockets, so the line is added that the real one prints.
    tools.mkdir()
    (tools / "pactl").write_text(f'''#!/bin/sh
[ "$*" = "list sinks" ] || exec /usr/bin/pactl "$@"
/usr/bin/pactl list sinks | sed "s/^\tFormats:/\tActive Port: $(cat {socket_name})\\n&/"
''')
    (tools / "pactl").chmod(0o755)
    os.environ.update(PATH=f"{tools}:{os.environ['PATH']}", GKDMUSIC_ES_INPUT=str(menu))

    def sink_volume(name="test"):
        text = subprocess.run(["pactl", "get-sink-volume", name], capture_output=True, text=True, check=True).stdout
        return int(text.split("%")[0].split()[-1])

    def remembered(value):
        wait_for(lambda: stored.read_text().splitlines() == ["other=1", f"audio.volume={value}"],
                 f"remembered volume {value}, is {stored.read_text()}", 5)

    def press_volume(step):
        """What the system's program does for a press of a volume button."""
        value = int(stored.read_text().split("audio.volume=")[1]) + step
        run("pactl", "set-sink-volume", "@DEFAULT_SINK@", f"{value}%")
        stored.write_text(f"other=1\naudio.volume={value}\n")
        return value

    # Headphones were plugged in before the start.
    stored.write_text("other=1\naudio.volume=60\n")
    socket_name.write_text("[Out] Headphones\n")
    run("pactl", "set-sink-volume", "test", "50%")
    identity.write_text("054c 0ce6\n")
    menu.write_text('''<inputList>
	<inputConfig type="joystick" deviceName="Other" deviceGUID="03000000010000000100000001000000">
		<input name="a" type="button" id="0" value="1" />
	</inputConfig>
	<inputConfig type="joystick" deviceName="DualSense" deviceGUID="0300fd574c050000e60c000011810000">
		<input name="a" type="button" id="1" value="1" />
		<input name="b" type="button" id="0" value="1" />
	</inputConfig>
</inputList>
''')
    process = launch()
    remembered(50)
    assert sink_volume() == 50
    time.sleep(4)
    assert press_volume(5) == 55

    # Another socket of the same output: the server sets its volume a moment after the change.
    socket_name.write_text("[Out] Speaker\n")
    run("pactl", "set-sink-mute", "test", "1")
    run("pactl", "set-sink-mute", "test", "0")
    time.sleep(0.5)
    run("pactl", "set-sink-volume", "test", "60%")
    remembered(60)
    assert sink_volume() == 60
    time.sleep(4)
    assert press_volume(5) == 65
    time.sleep(1)
    assert sink_volume() == 65
    remembered(65)

    # Another output, as where the speaker and the headphones are two of them.
    run("pactl", "load-module", "module-null-sink", "sink_name=phones")
    run("pactl", "set-sink-volume", "phones", "30%")
    time.sleep(1)
    remembered(65)  # Not in use yet.
    run("pactl", "set-default-sink", "phones")
    remembered(30)
    assert sink_volume("phones") == 30 and sink_volume() == 65
    run("pactl", "set-default-sink", "test")
    remembered(65)
    passed("rocknix: volume buttons go on from the volume of the output in use")

    # The button with A on it is SDL's "b", X is its "y". Library > All tracks > first row.
    press("rightshoulder", "dpdown", "b")
    # The page shows the song, and buttons work, before a slow card has stored anything.
    slow = Path(f"{PAD}.slow")
    slow.touch()
    press("b")
    wait_for(lambda: status()["state"] == "play", "playback with the A button", 10)
    time.sleep(0.5)
    # Over the information, left and right leave the play button of Now Playing chosen.
    press("y", "dpright", "dpright", "y", "b")
    wait_for(lambda: status()["state"] == "pause", "information with the X button", 5)
    slow.unlink()
    # Another gamepad beside it keeps its names.
    identity.write_text("045e 028e\n")
    press("a")
    wait_for(lambda: status()["state"] == "play", "playback with another gamepad", 10)
    press("x", "dpright", "dpright", "x", "a")
    wait_for(lambda: status()["state"] == "pause", "information with another gamepad", 5)
    pad("+back", "+start")
    assert_clean(process, "rocknix-exit")
    left = subprocess.run(["pgrep", "-af", "pactl subscribe|MX5K Music Player.sh"], capture_output=True, text=True).stdout
    assert not left, left

    # The lower button chosen as A in the system's menu.
    identity.write_text("054c 0ce6\n")
    menu.write_text(menu.read_text().replace('"a" type="button" id="1"', '"a" type="button" id="0"'))
    process = launch()
    press("rightshoulder", "dpdown", "a")
    press("a")
    wait_for(lambda: status()["state"] == "play", "playback with the lower button", 10)
    pad("+back", "+start")
    assert_clean(process, "rocknix-lower-button")
    passed("rocknix: buttons as in the system's menu")


def transfer():
    """Songs sent by a browser while the transfer screen is open."""
    names = {p.relative_to(MUSIC).as_posix() for p in MUSIC.rglob("*") if p.is_file()}
    os.environ["GKDMUSIC_TRANSFER_TEST"] = "0472@192.168.1.23"
    staging = MUSIC / ".mx5kmusic-transfer"
    song = (MUSIC / "盤A/01.flac").read_bytes()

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

    def found():
        return {p.relative_to(MUSIC).as_posix() for p in MUSIC.rglob("*") if p.is_file()}

    # What a transfer that ended with a flat battery has left.
    staging.mkdir()
    (staging / "part").write_bytes(b"half")
    process = launch()
    assert refused(), "nothing listens before the screen is open"
    press("leftshoulder", *["dpdown"] * 8)
    screenshot("50-transfer-row")
    press("a")
    wait_for(lambda: not refused(), "transfer server", 5)
    assert not (staging / "part").exists()
    screenshot("51-transfer-waiting")

    code, page = ask("GET", "/")
    assert code == 200 and "MX5K Music Player" in page and "0472" not in page
    assert ask("PUT", where("a.flac"), song) == (403, "login")
    assert ask("POST", "/check", "a.flac", "0" * 32) == (403, "login")
    assert ask("POST", "/login", "0000") == (403, "wrong")
    code, token = ask("POST", "/login", "0472")
    assert code == 200 and len(token) == 32
    assert ask("GET", "/../conf/layout", token=token)[0] == 404
    time.sleep(0.5)
    screenshot("52-transfer-connected")
    passed("transfer: only with the number on the screen")

    # Nothing leaves the music folder, and only songs and pictures come in.
    answers = {"新/甲/01 曲.flac": "new", "盤A/01.flac": "exists", "../out.flac": "name", "/etc/x.flac": "name", "a//b.flac": "name",
               "a/../../x.flac": "name", "a/.. /x.flac": "name", "..\\x.flac": "name", "._a.flac": "name", "run.sh": "type", "noend": "type",
               "盤A/01.flac/x.flac": "name", "x" * 300 + ".flac": "name", "B.JPG": "new", "a:b?.mp3": "new"}
    code, text = ask("POST", "/check", "\n".join(answers).encode(), token)
    free, *words = text.split("\n")[:-1]
    assert code == 200 and int(free) > 0 and words == list(answers.values()), (words, list(answers.values()))
    for path, word in answers.items():
        if word != "new":
            assert ask("PUT", where(path), b"x", token) == (409, word), path
    assert ask("PUT", where("empty.mp3"), b"", token) == (409, "empty")
    assert found() == names and (MUSIC / "盤A/01.flac").read_bytes() == song
    # Too much for the card, told before a byte of it was taken.
    link = http.client.HTTPConnection("127.0.0.1", 8080, timeout=20)
    link.putrequest("PUT", where("big.flac"))
    link.putheader("X-Token", token)
    link.putheader("Content-Length", str(int(free) * 4 + (1 << 40)))
    link.endheaders()
    assert link.getresponse().read() == b"space"
    link.close()
    passed("transfer: refuses other paths, other files and what is there")

    version = status()["playlist"]
    new = {"新/甲/01 曲.flac": song, "新/甲/cover.jpg": (WORK / "cover.jpg").read_bytes(), "Transfer/a:b?.flac": song}
    for n, (path, data) in enumerate(new.items(), 1):
        assert ask("PUT", where(path, n, len(new)), data, token, Expect="100-continue") == (200, "saved")
    stored = {path.translate(str.maketrans(":?", "__")): data for path, data in new.items()}
    assert found() == names | set(stored)
    assert all((MUSIC / path).read_bytes() == data for path, data in stored.items())
    assert ask("PUT", where("新/甲/01 曲.flac"), b"other", token) == (409, "exists")
    songs = {path for path in stored if path.endswith(".flac")}
    wait_for(lambda: files() == names | songs, "received songs in the library", 20)
    assert status()["playlist"] == version
    time.sleep(0.5)
    screenshot("53-transfer-saved")
    passed("transfer: songs arrive complete and join the library")

    # One that is cut leaves nothing, and while it runs, leaving has to be confirmed.
    def half(path):
        link = socket.create_connection(("127.0.0.1", 8080))
        link.sendall(f"PUT {where(path, 3, 12)} HTTP/1.1\r\nX-Token: {token}\r\nContent-Length: 20000000\r\n\r\n".encode() + bytes(9000000))
        wait_for((staging / "part").exists, "part of a file", 5)
        return link

    link = half("切/れた.flac")
    assert ask("PUT", where("x.flac"), song, token) == (409, "busy")
    link.close()
    wait_for(lambda: not (staging / "part").exists(), "end of the cut transfer", 5)
    assert found() == names | set(stored) and not (MUSIC / "切").exists()
    link = half("切/れた.flac")
    time.sleep(1)
    screenshot("54-transfer-running")
    pad("+b")
    time.sleep(1)
    pad("-b")  # Holding the button, which elsewhere shows Now Playing, does nothing here.
    press("b")
    time.sleep(0.5)
    screenshot("55-transfer-leave")
    assert not refused() and (staging / "part").exists()
    press("b")
    wait_for(refused, "end of the server", 5)
    link.close()
    assert found() == names | set(stored) and not staging.exists() and not (MUSIC / "切").exists()
    passed("transfer: a cut file leaves nothing")

    # Open again: the old token is worthless, and wrong numbers come to an end.
    press("a")
    wait_for(lambda: not refused(), "transfer server again", 5)
    assert ask("PUT", where("x.flac"), song, token) == (403, "login")
    assert [ask("POST", "/login", "1111")[1] for _ in range(10)] == ["wrong"] * 9 + ["blocked"]
    assert ask("POST", "/login", "0472") == (403, "blocked")
    time.sleep(0.5)
    screenshot("56-transfer-blocked")
    # Silent connections do not keep the server from others, nor from closing.
    idle = [socket.create_connection(("127.0.0.1", 8080)) for _ in range(5)]
    assert ask("GET", "/")[0] == 200
    press("b")
    wait_for(refused, "end of the server with open connections", 5)
    for one in idle:
        one.close()
    # SELECT and START leave the app from here too.
    press("a")
    wait_for(lambda: not refused(), "transfer server at the end", 5)
    pad("+back", "+start")
    assert_clean(process, "transfer-exit")
    assert refused() and not staging.exists()
    passed("transfer: wrong numbers come to an end")

    shutil.rmtree(MUSIC / "新")
    shutil.rmtree(MUSIC / "Transfer")
    MUSIC.rename(WORK / "away")
    process = launch()
    press("leftshoulder", *["dpdown"] * 8, "a")
    assert refused() and not MUSIC.exists()
    screenshot("57-transfer-no-folder")
    press("b")
    pad("+back", "+start")
    assert_clean(process, "transfer-no-folder")
    (WORK / "away").rename(MUSIC)
    del os.environ["GKDMUSIC_TRANSFER_TEST"]


def assert_clean_knulli(process, label, remembered):
    """The launcher may have to wait for the system's programs; then nothing is left."""
    process.wait(timeout=30)
    assert not remembered.exists(), label
    assert_clean(process, label)


# Each part starts from a new installation and can run by itself.
def info():
    """X tells about the chosen song, and held for three seconds it asks whether to delete the file."""
    album = [f"情報A/{i} 曲.{ext}" for i, ext in enumerate(("flac", "mp3", "m4a", "opus"), 1)]
    codecs = {"flac": ["-c:a", "flac"], "mp3": ["-c:a", "libmp3lame", "-b:a", "192k"], "m4a": ["-c:a", "aac"], "opus": ["-c:a", "libopus"]}
    for i, uri in enumerate(album, 1):
        ext = uri.rsplit(".", 1)[1]
        extra = {"flac": ["TRACKTOTAL=25", "DISCTOTAL=2"], "opus": ["R128_TRACK_GAIN=-1280", "R128_ALBUM_GAIN=-2560"]}.get(ext, [])
        if ext != "opus":
            extra = extra + ["replaygain_track_gain=-8.80 dB", "replaygain_album_gain=-7.5 dB", "replaygain_track_peak=0.98"]
        extra += ["disc=1" if ext in ("flac", "opus") else "disc=1/2", "date=2022-05-01", "album_artist=合奏団", "composer=作曲者"]
        tone(MUSIC / uri, 300 + 50 * i, *codecs[ext], *[word for item in extra for word in ("-metadata", item)],
             title=f"曲 {i}", album="情報の試験", artist="奏者甲" if i % 2 else "奏者乙", genre="Game",
             track=i if ext in ("flac", "opus") else f"{i}/25", seconds=30, art=WORK / "cover.jpg" if ext in ("flac", "mp3") else None)
    long = "情報B/とても長い名前のファイル " + "あいうえお" * 12 + ".flac"
    tone(MUSIC / long, 700, "-c:a", "flac", title="長い名前", album="別の盤", artist="奏者甲")
    process = launch()

    def queue():
        return [row.split(":", 1)[1].removeprefix("file: ") for row in mpd("playlist")]

    def playing(uri):
        wait_for(lambda: (status()["state"], status("currentsong").get("file")) == ("play", uri), f"play {uri}", 8)

    def hold_x(seconds):
        pad("+x")
        time.sleep(seconds - 0.5)
        pad("-x")

    def comments(uri):
        return {key.lower(): value for key, value in (row.split(": ", 1) for row in mpd(f'readcomments "{uri}"'))}

    found = [comments(uri) for uri in album]
    assert found[0]["tracktotal"] == "25" and found[0]["disctotal"] == "2", found[0]
    assert found[1]["track"] == "2/25" and found[1]["disc"] == "1/2", found[1]
    assert found[2]["track"] == "3/25" and found[2]["disc"] == "1/2", found[2]
    assert found[3]["r128_track_gain"] == "-1280", found[3]
    assert all(one["replaygain_track_gain"] == "-8.80 dB" for one in found[:2]), found  # ffmpeg writes none to M4A.
    passed("totals and ReplayGain values are read from the tags")

    # From the queue, for each kind of file.
    for uri in (*album, long):
        mpd(f'add "{uri}"')
    mpd('save "削除の試験"')
    mpd("play 0")
    time.sleep(1)
    press("rightshoulder", "rightshoulder")
    for i, name in enumerate(("flac", "mp3", "m4a", "opus", "long")):
        press("x")
        time.sleep(1)
        screenshot(f"60-info-{name}-file")
        press("dpright")
        screenshot(f"61-info-{name}-tags")
        press("b", "dpdown")
    assert status()["state"] == "play" and queue() == [*album, long], "X only tells"
    passed("X tells about a song")

    # The last page leads to the album in the Library, with the songs of others too.
    press("leftshoulder", "leftshoulder", "x", "dpleft")
    time.sleep(2)
    screenshot("62-info-artist")
    press("a")
    time.sleep(1)
    screenshot("63-album-from-info")
    mpd("clear")
    press("dpdown", "a")
    playing(album[1])
    assert queue() == album, queue()
    passed("an album is opened from the information")

    press("rightshoulder")
    file = MUSIC / album[1]
    hold_x(2)
    screenshot("64-info-after-two-seconds")
    press("x")
    hold_x(3.5)
    screenshot("65-delete-question")
    press("a")
    time.sleep(1)
    assert file.exists() and queue() == album, "cancel is chosen first"
    pad("+x")
    press("dpdown", "dpup")  # Other buttons in between make it do nothing.
    time.sleep(3)
    pad("-x")
    press("x")  # Opens the information, and closes nothing else.
    screenshot("66-hold-interrupted")
    assert file.exists()
    hold_x(3.5)  # From the information as well.
    press("dpdown", "a")
    wait_for(lambda: not file.exists(), "the file is deleted", 5)
    screenshot("67-deleted")
    playing(album[2])
    rest = [album[0], *album[2:]]
    wait_for(lambda: queue() == rest, "the queue without the deleted song", 10)
    wait_for(lambda: album[1] not in files(), "the library without the deleted song", 10)
    assert all((MUSIC / uri).exists() for uri in (*rest, long))
    time.sleep(3)
    screenshot("68-album-stays-open")
    press("dpdown", "a")
    playing(album[3])
    assert queue() == rest, queue()
    passed("holding X deletes the file after a confirmation")

    # The playlist still names the deleted file, and plays without it.
    press("rightshoulder", "b", "b", "b", "x", *["dpdown"] * 5, "a", "a")
    time.sleep(1)
    screenshot("69-playlist-with-deleted")
    press("a")
    playing(album[0])
    assert queue()[-4:] == [album[0], album[2], album[3], long], queue()
    mpd('rm "削除の試験"')
    passed("a playlist plays without a deleted file")
    pad("+back", "+start")
    assert_clean(process, "info")


PARTS = {"info": info, "scenarios": scenarios, "browse": browsing, "transfer": transfer, "plumos": plumos, "zyperos": zyperos, "knulli": knulli, "rocknix": rocknix}

if __name__ == "__main__":
    main()
