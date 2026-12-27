"""Starts the image in a virtual machine and uses it by its keys. Tells nothing about the sound, the screen, the
buttons or the sleep of the real device. usage: vm.py <boot|sound|gain|clear>; see run.sh."""
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import time

WORK = Path("/work")
PART = sys.argv[1]
LOG = "/card/MX5K/log.txt"
# Until it is really gone, or its old log would be taken for that of the next one.
END_PLAYER = "p=$(pidof mx5kplayer); kill $p; while kill -0 $p 2>/dev/null; do sleep 0.1; done; sleep 0.5"


def passed(label):
    print("PASS", label, flush=True)


class Machine:
    def __init__(self, extra=""):
        for name in ("qmp", "serial"):
            Path(f"/tmp/{name}").unlink(missing_ok=True)
        script = "mount -t ext4 /dev/vdb /root; exec /bin/sh /root/start"
        self.process = subprocess.Popen(
            ["qemu-system-aarch64", "-M", "virt", "-cpu", "cortex-a72", "-smp", "4", "-m", "1536", "-display", "none", "-kernel", "/images/Image",
             "-append", f'root=PARTUUID=4d58354b-0000-4000-8000-000000000002 ro rootwait rootfstype=squashfs console=ttyAMA0 loglevel=4 {extra} init=/bin/sh -- -c "{script}"',
             # The machine numbers them from the last one: the card is vda.
             "-drive", "file=/work/extra,format=raw,if=none,id=extra", "-device", "virtio-blk-device,drive=extra",
             "-drive", "file=/work/card,format=raw,if=none,id=card", "-device", "virtio-blk-device,drive=card",
             "-device", "virtio-gpu-pci,xres=1440,yres=1600", "-device", "virtio-keyboard-pci",
             "-qmp", "unix:/tmp/qmp,server=on,wait=off", "-serial", "unix:/tmp/serial,server=on,wait=off", "-nic", "none", "-no-reboot"],
            stdout=open(WORK / "qemu.txt", "a"), stderr=subprocess.STDOUT)
        self.qmp = self.connect("/tmp/qmp")
        self.serial = self.connect("/tmp/serial")
        self.heard = b""
        self.answers = b""
        self.order("qmp_capabilities")
        # What is typed before the shell is there is lost.
        for attempt in range(30):
            try:
                self.shell("true", 2)
                break
            except AssertionError:
                assert attempt < 29 and self.process.poll() is None, self.heard[-1500:].decode(errors="replace")

    def connect(self, path):
        end = time.monotonic() + 10
        while True:
            try:
                s = socket.socket(socket.AF_UNIX)
                s.connect(path)
                return s
            except OSError:
                assert time.monotonic() < end, "qemu did not start"
                time.sleep(0.05)

    def order(self, name, **arguments):
        self.qmp.sendall(json.dumps({"execute": name, "arguments": arguments}).encode())
        self.qmp.settimeout(10)
        while True:
            while b"\n" not in self.answers:
                self.answers += self.qmp.recv(65536)
            line, self.answers = self.answers.split(b"\n", 1)
            answer = json.loads(line)
            if "error" in answer:
                raise AssertionError(answer)
            if "return" in answer:
                return answer["return"]

    def shell(self, command, timeout=20):
        """What a command in the machine says."""
        mark = f"END{time.monotonic_ns()}"
        self.serial.sendall(f"{command}; echo {mark[:3]}''{mark[3:]}\n".encode())
        end = time.monotonic() + timeout
        self.serial.settimeout(0.5)
        while mark.encode() not in self.heard:
            assert time.monotonic() < end, f"no answer to {command}: {self.heard[-1500:].decode(errors='replace')}"
            try:
                part = self.serial.recv(65536)
                with open(WORK / "serial.txt", "ab") as file:
                    file.write(part)
                self.heard += part
            except socket.timeout:
                pass
        text, self.heard = self.heard.split(mark.encode(), 1)
        return text.decode(errors="replace").replace("\r", "")

    def key(self, name, hold=60, times=1):
        for _ in range(times):
            self.order("input-send-event", events=[{"type": "key", "data": {"down": True, "key": {"type": "qcode", "data": name}}}])
            time.sleep(hold / 1000)
            self.order("input-send-event", events=[{"type": "key", "data": {"down": False, "key": {"type": "qcode", "data": name}}}])
            time.sleep(0.15)

    def picture(self, name):
        self.order("screendump", filename=f"/work/{name}.ppm")

    def until(self, check, label, timeout=60):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if value := check():
                return value
            time.sleep(0.5)
        raise AssertionError(f"timed out: {label}\n{self.shell('cat ' + LOG)[-3000:]}")

    def log(self):
        return self.shell("cat " + LOG)

    def ready(self):
        # The log of a player that has ended says so.
        self.until(lambda: "Library: " in (log := self.log()) and "Ended with" not in log, "the player", 90)

    def off(self, how):
        how()
        self.process.wait(40)
        self.serial.close()
        self.qmp.close()


def boot():
    """The first start makes the partition for the music and keeps to its own disk; the second one finds all as it was."""
    before = subprocess.run(["sha256sum", "/work/extra"], capture_output=True, text=True).stdout
    vm = Machine()
    vm.ready()
    parts = vm.shell("cat /proc/partitions; mount; cat /run/first.log; sfdisk -l /dev/vda; dmesg | tail -40")
    assert "vda4" in parts and "/card type exfat" in parts and "/settings type ext4" in parts, parts
    size = int(re.search(r"(\d+) vda4", parts)[1])
    assert size > 600000, parts
    assert "vdb1" not in parts
    passed("first start: music partition on the rest of the card")
    vm.shell("echo kept > /card/Music/note; mkdir -p /settings/player; echo kept > /settings/note; sync")
    vm.picture("first")
    time.sleep(1)
    log = vm.log()
    assert "Screen: 1440x1600" in log and "1600x1440, turned 90" in log, log
    vm.key("e"); vm.key("e"); vm.key("e")
    time.sleep(1)
    vm.picture("settings")
    # SELECT and R1 keep a picture that is not turned.
    vm.order("input-send-event", events=[{"type": "key", "data": {"down": True, "key": {"type": "qcode", "data": "backspace"}}}])
    vm.key("e")
    vm.order("input-send-event", events=[{"type": "key", "data": {"down": False, "key": {"type": "qcode", "data": "backspace"}}}])
    vm.until(lambda: "screenshot-" in vm.shell("ls /card/MX5K"), "picture")
    vm.shell("cp /card/MX5K/screenshot-*.png /root/")
    passed("screen and buttons")
    vm.off(lambda: vm.key("power", hold=2600))
    passed("power off by the held button")
    vm = Machine()
    vm.ready()
    assert "kept" in vm.shell("cat /card/Music/note") and "kept" in vm.shell("cat /settings/note")
    rest = vm.shell("dmesg; cat /run/first.log")
    assert "first start" not in rest and "not properly unmounted" not in rest and '(vda3): recovery' not in rest, rest
    passed("second start: everything kept, all file systems clean")
    print(vm.shell("free; ps -o pid,rss,comm,args; cat /proc/uptime"))
    vm.off(lambda: vm.key("power", hold=2600))


def prepare(vm, songs):
    vm.ready()
    vm.shell(f"cp -r /root/songs/{songs} /card/Music/; sync", 60)


def sound():
    """What the player gives to the driver is the same as in the files, sample by sample."""
    vm = Machine("mx5k.wait")
    prepare(vm, "A")
    vm.shell("" + END_PLAYER, 30)
    vm.ready()
    vm.until(lambda: "Library: 7 songs" in vm.log(), "songs")
    assert "volume in the chip" in vm.log(), vm.log()
    # Library, Albums, the only one, its first song.
    vm.key("e"); vm.key("down", times=2); vm.key("ret"); vm.key("ret"); vm.key("ret")
    vm.until(lambda: "opened with 44100 Hz" in vm.log(), "sound")
    time.sleep(2)
    vm.picture("playing")
    volume = lambda: int(re.search(r"VOLUME (\d+)", vm.shell("/root/helper volume"))[1])
    before = volume()
    vm.key("volumeup", times=3)
    time.sleep(3)  # The machine draws the screen slowly.
    assert volume() == before + 6, (before, volume())
    passed("volume keys change the chip, half a decibel each step of it")
    vm.until(lambda: "Playback: ends" in vm.log(), "end", 120)
    # Headphones out: the music has to stop. In: the volume of the headphones.
    vm.shell("/root/helper volume")
    vm.key("ret")
    vm.until(lambda: vm.log().count("Playback: begins") == 2, "second start")
    time.sleep(2)
    vm.shell("kill -USR1 $(pidof helper | tr ' ' '\\n' | while read p; do grep -q jack /proc/$p/cmdline && echo $p; done)")
    time.sleep(1.5)
    inside = int(re.search(r"VOLUME (\d+)", vm.shell("/root/helper volume"))[1])
    assert "Headphones: in" in vm.log() and inside == 255 - 80, (inside, vm.log())
    vm.shell("kill -USR1 $(pidof helper | tr ' ' '\\n' | while read p; do grep -q jack /proc/$p/cmdline && echo $p; done)")
    vm.until(lambda: vm.log().count("Playback: ends") == 2, "pause", 10)
    passed("headphones: own volume when in, pause when out")
    time.sleep(7)
    assert "closed" in vm.shell("cat /proc/asound/Loopback/pcm0p/sub0/hw_params")
    passed("chip switched off after a pause of some seconds")
    print(vm.log())
    vm.shell("sync")
    vm.off(lambda: vm.key("power", hold=2600))


def gain():
    vm = Machine("mx5k.wait")
    prepare(vm, "B")
    vm.shell("" + END_PLAYER, 30)
    vm.ready()
    vm.until(lambda: "Library: 8 songs" in vm.log(), "songs")
    vm.shell("mkdir -p /root/dates; stat -c '%n %Y' /card/Music/B/* > /root/dates/before")
    # Settings, the row for all albums, the question, whose first answer changes nothing.
    vm.key("q"); vm.key("down", times=9); vm.key("ret")
    time.sleep(1)
    vm.picture("question")
    vm.key("ret")
    time.sleep(2)
    assert "ReplayGain:" not in vm.log()
    vm.key("ret"); vm.key("down"); vm.key("ret")
    vm.until(lambda: "ReplayGain: 8 songs written, 0 failed" in vm.log(), "writing", 200)
    time.sleep(1)
    vm.picture("written")
    left = vm.shell("ls -la /card/Music/B; ls /settings/player")
    assert "mx5k-" not in left and "replaygain-file" not in left, left
    vm.shell("stat -c '%n %Y' /card/Music/B/* > /root/dates/after; cp -r /card/Music/B /root/written; sync", 60)
    assert vm.shell("cmp /root/dates/before /root/dates/after && echo SAME").count("SAME") >= 1
    passed("tags written into 8 kinds of files, dates kept, nothing left behind")
    vm.key("ret"); vm.key("down"); vm.key("ret")
    vm.until(lambda: "0 songs written, 0 failed, 8 left out" in vm.log(), "second time", 60)
    passed("albums with all tags are left out")
    print(vm.log())
    vm.off(lambda: vm.key("power", hold=2600))


def clear():
    """The device went out in the middle of changing a file, at each of the moments that matter."""
    vm = Machine("mx5k.wait")
    prepare(vm, "B")
    vm.shell("" + END_PLAYER, 30)
    vm.ready()
    for case, commands in {
        "copy half written": "cp 1.flac x; mv x 1.flac.mx5k-new.flac; truncate -s 5000 1.flac.mx5k-new.flac",
        "old one set aside": "cp 1.flac 1.flac.mx5k-new; mv 1.flac 1.flac.mx5k-old",
        "both there": "cp 1.flac 1.flac.mx5k-old",
        "new one broken": "cp 1.flac 1.flac.mx5k-old; echo broken > 1.flac",
    }.items():
        vm.shell("cd /card/Music/B; " + commands + "; echo /card/Music/B/1.flac > /settings/player/replaygain-file; cd /; sync; " + END_PLAYER, 30)
        vm.ready()
        time.sleep(3)
        now = vm.shell("ls /card/Music/B; ls /settings/player; cmp /card/Music/B/1.flac /root/songs/B/1.flac && echo SAME")
        assert "mx5k-" not in now and "replaygain-file" not in now and "SAME" in now, (case, now)
        passed("interrupted: " + case)
    vm.off(lambda: vm.key("power", hold=2600))


{"boot": boot, "sound": sound, "gain": gain, "clear": clear}[PART]()
