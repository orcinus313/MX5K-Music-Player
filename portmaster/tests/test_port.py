"""Drive the packaged launcher end to end. Runs inside the build container (see run.sh).

The arm64 programs run under QEMU user mode through small wrappers in an installed
copy; the launcher itself is the packaged file, unchanged.
"""
import array
import glob
import math
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import time
import zipfile

WORK = Path("/work")
PORTS = WORK / "roms/ports"
PORT = PORTS / "gkdmusic"
MUSIC = WORK / "roms/music"
CONF = PORT / "conf"
PAD = WORK / "pad"
XDG = WORK / "xdg"
PIDFILE = Path("/tmp/gkdmusic-mpd.pid")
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
    raise AssertionError("timed out: " + label)


def passed(label):
    print("PASS", label, flush=True)


def tone(path, frequency, *codec, title, album, art=None, track=None, seconds=20):
    path.parent.mkdir(parents=True, exist_ok=True)
    cover = ["-i", art, "-map", "0:a", "-map", "1:v", "-c:v", "copy", "-disposition:v", "attached_pic"] if art else []
    run("ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
        f"sine=frequency={frequency}:sample_rate=44100:duration={seconds}", *cover, "-ac", 2, *codec,
        *(["-metadata", f"track={track}"] if track else []),
        "-metadata", f"title={title}", "-metadata", "artist=試験の音", "-metadata", f"album={album}", path)


def install():
    with zipfile.ZipFile("/gkdmusic.zip") as archive:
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
    return glob.glob("/tmp/gkdmusic.*/mpd.sock")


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
    press("dpdown", "a")
    assert played(count=3) == [3, 0, 1]
    assert status()["playlist"] == version, "the same album must not be queued again"
    mpd("repeat 0")
    passed("repeat goes round within the album")

    press("dpup", "dpup", "y", "a")  # Second song, from its menu.
    assert played() == [1, 2, 3]
    mpd("random 1")
    press("a")
    heard = played()
    assert heard[0] == 1 and sorted(heard) == [0, 1, 2, 3], heard
    mpd("random 0")
    passed("song menu and shuffle stay within the album")

    press("b", "dpdown", "dpdown", "a", "a")
    wait_for(lambda: status()["state"] == "play", "other album")
    assert queue() == ["盤A/01.flac"], queue()
    passed("another album replaces the queue")

    mpd("clear")
    shutil.rmtree(folder)
    wait_for(lambda: files() == names, "album removed")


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
    process = subprocess.Popen(["bash", str(PORTS / "GKD Music Player.sh")], start_new_session=True)
    wait_for(sockets, "MPD socket")
    wait_for(lambda: "gkd-dap-ui.real" in processes(), "player process")
    wait_for(lambda: "updating_db" not in status(), "library update")
    # The window reads the pad only after its first frame.
    window = wait_for(lambda: subprocess.run(["xdotool", "search", "--onlyvisible", "--name", "GKD-DAP"],
                                             capture_output=True, text=True).stdout.split(), "window")
    # There is no window manager to give it the focus, without which the player ignores the pad.
    run("xdotool", "windowfocus", "--sync", window[-1])
    time.sleep(3)
    return process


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
    assert not glob.glob("/tmp/gkdmusic*"), glob.glob("/tmp/gkdmusic*")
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
        tone(MUSIC / folder / "01.flac", frequency, "-c:a", "flac", title=f"同名アルバム {folder}", album="Best")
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
        scenarios()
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
    press("leftshoulder")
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

    # Settings > library update starts one update job.
    press("rightshoulder", "rightshoulder", *["dpdown"] * 5)
    screenshot("05-settings")
    job = int(status("update")["updating_db"])
    wait_for(lambda: "updating_db" not in status(), "first update job")
    press("a")
    wait_for(lambda: "updating_db" not in status(), "update job from the gamepad")
    assert int(status("update")["updating_db"]) == job + 2
    passed("library update from Settings")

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
    press("start")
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
    press("start")
    wait_for(lambda: status()["state"] == "play", "playback before the kill")
    orphan = processes()["mpd.real"]
    process.kill()
    process.wait()
    os.kill(processes()["gkd-dap-ui.real"], signal.SIGKILL)
    for folder in glob.glob("/tmp/gkdmusic.*"):
        shutil.rmtree(folder)
    process = launch()
    assert processes()["mpd.real"] != orphan and not Path(f"/proc/{orphan}").exists()
    passed("leftover MPD is replaced")

    # Settings > last row leaves the app.
    press("leftshoulder", *["dpdown"] * 7, "a")
    assert_clean(process, "exit-settings")

    # A missing card keeps the library.
    (WORK / "roms/away").mkdir()
    MUSIC.rename(WORK / "roms/away/music")
    process = launch()
    assert files() == names
    pad("+back", "+start")
    assert_clean(process, "missing-music-folder")
    (WORK / "roms/away/music").rename(MUSIC)

    # config.ini as Windows editors save it.
    (WORK / "別の 音楽").mkdir()
    shutil.copyfile(MUSIC / "盤A/01.flac", WORK / "別の 音楽/曲.flac")
    (CONF / "config.ini").write_bytes(f"# 設定\r\nMUSIC_DIR = {WORK}/別の 音楽  \r\n".encode())
    process = launch()
    assert files() == {"曲.flac"}, files()
    pad("+back", "+start")
    assert_clean(process, "custom-music-folder")


if __name__ == "__main__":
    main()
