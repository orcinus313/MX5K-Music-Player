"""Capture every page of the packaged port at one screen size, for review by eye.

Runs inside the build container: screens.py <width>x<height> [en] (see run.sh).
"""
import os
import subprocess
import sys

import test_port as port


def main(size, language="ja"):
    port.install()
    (port.PORT / "conf").mkdir(exist_ok=True)
    (port.PORT / "conf/layout.ui").write_text(f"language={language}\n")
    (port.PORT / "conf/layout").write_text("layout=top\n")  # From an older version; it has no effect.
    port.run("convert", "-size", "500x500", "gradient:teal-navy", port.WORK / "cover.jpg")
    names = ["風の記憶 — とても長い曲名の表示確認　ＪＰ ｶﾀｶﾅ / English", "Blue Hour", "雨のあと", "夜明け", "Interlude",
             "青空へ", "Night Train", "終曲"]
    for i, name in enumerate(names):
        port.tone(port.MUSIC / f"盤{i}/{i:02d}.flac", 300 + 40 * i, "-c:a", "flac", title=name,
                  album=f"アルバム {name}", art=port.WORK / "cover.jpg" if i % 2 == 0 else None)
    (port.XDG / "pulse").mkdir(parents=True)
    port.XDG.chmod(0o700)
    (port.WORK / "share").mkdir()
    (port.WORK / "share/PortMaster").symlink_to(port.PORTS / "PortMaster")
    port.LIGHT.parent.mkdir(parents=True)
    port.LIGHT.write_text("0\n")
    os.environ.update(XDG_RUNTIME_DIR=str(port.XDG), XDG_DATA_HOME=str(port.WORK / "share"), DISPLAY=":99",
                      SDL_VIDEODRIVER="x11", PULSE_SERVER=f"unix:{port.XDG}/pulse/native",
                      GKDMUSIC_BACKLIGHT_ROOT=str(port.LIGHT.parent.parent),
                      GKDMUSIC_TRANSFER_TEST="0472@192.168.100.123")
    os.makedirs(os.environ["HOME"], exist_ok=True)
    helpers = [
        subprocess.Popen(["Xvfb", ":99", "-screen", "0", size + "x24", "-noreset"], stderr=subprocess.DEVNULL),
        subprocess.Popen(["pulseaudio", "-n", "--exit-idle-time=-1", "--use-pid-file=no", "--disable-shm=yes",
                          "-L", "module-null-sink sink_name=test rate=44100",
                          "-L", f"module-native-protocol-unix auth-anonymous=1 socket={port.XDG}/pulse/native"],
                         stderr=subprocess.DEVNULL)]
    try:
        port.wait_for((port.XDG / "pulse/native").exists, "sound server")
        process = port.launch()
        shot, press = port.screenshot, port.press
        shot("01-empty")
        for uri in sorted(port.files()):
            port.mpd(f'add "{uri}"')
        port.mpd("play 0")
        port.time.sleep(3)
        port.pad("+y")
        port.time.sleep(1)
        port.pad("-y")
        port.mpd("repeat 1")
        port.mpd("single 1")
        port.time.sleep(1)
        shot("02-playing")
        press("x")
        port.time.sleep(1)
        shot("20-info-file")
        press("dpright")
        shot("21-info-tags")
        press(*["dpdown"] * 8)
        shot("22-info-tags-end")
        press("dpright")
        port.time.sleep(4)
        shot("23-info-artist")
        press("b")
        port.pad("+x")
        port.time.sleep(3)
        port.pad("-x")
        shot("24-delete-question")
        press("b")
        press("rightshoulder")
        shot("04-library")
        press("a")
        port.time.sleep(3)
        shot("05-recent")
        press("b", "dpdown", "a", *["dpdown"] * 5)
        shot("06-tracks")
        press("y")
        port.time.sleep(1)
        shot("07-menu")
        press("b", "b", *["dpdown"] * 6, "a")
        port.time.sleep(1)
        shot("08-search")
        press("a", "start")
        shot("08-search-results")
        # Playlists: with none saved, the first press asks for a name.
        press("b", "dpdown", "a", "a", "a", "dpdown", "a")
        shot("09-keyboard")
        press("b", "b", "rightshoulder")
        port.time.sleep(1)
        shot("10-queue")
        press("y")
        shot("11-queue-menu")
        press("b", "rightshoulder")
        shot("12-settings")
        press(*["dpdown"] * 8, "a")
        port.time.sleep(1)
        shot("14-transfer")
        press("b", "dpdown", "dpdown")
        shot("13-settings-end")
        press(*["dpup"] * 3, "a")
        shot("18-music-folder")
        press("dpdown", "a")
        shot("19-music-folder-open")
        press("b", "b", *["dpup"] * 4, "a")
        shot("15-settings-swapped")
        press("leftshoulder")
        shot("16-queue-swapped")
        press("leftshoulder", "leftshoulder")
        shot("17-playing-swapped")
        port.pad("+back", "+start")
        port.assert_clean(process, "screens-" + size)
    finally:
        for helper in helpers:
            helper.terminate()


if __name__ == "__main__":
    main(*sys.argv[1:])
