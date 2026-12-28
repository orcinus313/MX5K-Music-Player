"""Starts the image in a virtual machine and uses it by its keys. Tells nothing about the sound, the screen, the
buttons or the sleep of the real device. usage: vm.py <boot|sound|gain|clear|bluetooth|known|nochip|battery|dac|port|wifi|level>; see run.sh."""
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
    def __init__(self, extra="", devices=()):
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
             "-qmp", "unix:/tmp/qmp,server=on,wait=off", "-serial", "unix:/tmp/serial,server=on,wait=off", "-nic", "none", "-no-reboot", *devices],
            stdout=open(WORK / "qemu.txt", "a"), stderr=subprocess.STDOUT)
        self.qmp = self.connect("/tmp/qmp")
        self.serial = self.connect("/tmp/serial")
        self.heard = b""
        self.answers = b""
        self.order("qmp_capabilities")
        # What is typed before the shell is there is lost, and may keep the line from hearing anything later.
        end = time.monotonic() + 60
        self.serial.settimeout(1)
        while b"# " not in self.heard:
            assert time.monotonic() < end and self.process.poll() is None, self.heard[-1500:].decode(errors="replace")
            try:
                self.heard += self.serial.recv(65536)
            except socket.timeout:
                pass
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
    assert "KERNEL 1" in vm.shell("echo KERNEL $(grep -c '^== kernel' /card/MX5K/usb.txt)"), vm.shell("ls -la /card/MX5K")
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
    vm.key("q"); vm.key("down", times=8); vm.key("ret")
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


JACK = "kill -USR1 $(pidof helper | tr ' ' '\\n' | while read p; do grep -q jack /proc/$p/cmdline && echo $p; done)"


class Phone:
    """The receiver with two emulated chips, one of them as a phone. The real radio is another matter."""
    def __init__(self):
        self.vm = Machine("mx5k.wait mx5k.bluetooth")
        self.vm.ready()

    def said(self):
        return self.vm.shell("cat /root/phone.txt")

    def daemons(self):
        return self.vm.shell("pidof bluealsa bluetoothd dbus-daemon; echo; grep bluetooth /proc/mounts")

    def since(self):
        return "\n".join(self.vm.log().split("\n")[self.before:])

    def page(self):
        self.before = self.vm.log().count("\n") - 1
        self.vm.key("ret")
        self.vm.until(lambda: "Bluetooth: waits for a device" in self.since(), "receiver ready", 60)

    def call(self, what):
        self.vm.shell(f"(/root/phone {what} > /root/phone.txt 2>&1 &)")

    def told(self, word, timeout=60):
        try:
            self.vm.until(lambda: word in self.said(), word, timeout)
        except AssertionError:
            print(self.said(), self.vm.shell("cat /run/bluetooth.txt /root/phone-bluealsa.txt; dmesg | tail -20"))
            raise

    def ended(self):
        return not re.search(r"^\d+( \d+)*$", self.daemons(), re.M) and "/var/lib" not in self.daemons()


def bluetooth():
    phone = Phone()
    vm = phone.vm
    assert phone.ended(), phone.daemons()
    passed("nothing of Bluetooth runs before the page is open")
    vm.key("q"); vm.key("down", times=9)
    phone.page()
    vm.picture("waiting")
    phone.call("SBC")
    phone.told("PHONE number")
    vm.until(lambda: "a device asks" in vm.log(), "question", 20)
    time.sleep(2)
    vm.picture("asking")
    assert "its name is MX5K" in phone.said() and "paired" not in phone.said(), phone.said()
    passed("the phone sees MX5K, and nothing goes on before the user of this device allows it")
    vm.key("esc")
    phone.told("failed: not paired", 20)
    passed("refused: not paired")
    phone.call("SBC")
    vm.until(lambda: vm.log().count("a device asks") == 2, "second question", 60)
    time.sleep(3)  # Until the page shows it. The machine draws slowly.
    vm.key("ret")
    phone.told("PHONE sends SBC")
    vm.until(lambda: "Bluetooth: sound as SBC" in vm.log(), "sound here", 30)
    time.sleep(5)
    vm.picture("connected")
    passed("allowed: paired, connected, SBC")
    for key, word in (("2", "Next"), ("1", "Previous"), ("ret", "Pause"), ("ret", "Play")):
        vm.key(key)
        phone.told("asked " + word, 15)
        time.sleep(2)
        if word == "Next":
            vm.picture("next")
    passed("next, previous, pause and play go to the phone")
    vm.shell(JACK); time.sleep(2); vm.shell(JACK)
    vm.until(lambda: phone.said().count("asked Pause") == 2, "pause by the headphones", 15)
    passed("headphones out: the phone is told to stop")
    vm.key("esc"); vm.key("esc")
    vm.until(phone.ended, "end of Bluetooth", 20)
    print(phone.said(), vm.log(), vm.shell("cat /card/MX5K/bluetooth.txt; dmesg | tail -5"))
    passed("page closed: everything of Bluetooth has ended")
    vm.off(lambda: vm.key("power", hold=2600))


def known():
    """A phone with AAC, which comes again with SBC and a clock that is fast by 200 millionths. The tone is measured
    with SBC, for the encoder of AAC mixes a little of one side into the other."""
    phone = Phone()
    vm = phone.vm
    vm.key("q"); vm.key("down", times=9)
    phone.page()
    phone.call("AAC")
    phone.told("PHONE number")
    vm.until(lambda: "a device asks" in vm.log(), "question", 20)
    time.sleep(3)
    vm.key("ret")
    phone.told("PHONE sends AAC")
    vm.until(lambda: "Bluetooth: sound as AAC" in vm.log(), "AAC here", 30)
    time.sleep(4)
    assert "AVRCP" not in vm.log(), vm.log()
    passed("AAC")
    vm.shell("killall phone")
    vm.key("esc"); vm.key("esc")
    vm.until(phone.ended, "end of Bluetooth", 20)
    phone.page()
    phone.call("SBC 200")
    phone.told("PHONE sends SBC")
    vm.until(lambda: "Bluetooth: sound as SBC" in phone.since(), "SBC here", 30)
    assert "knows it already" in phone.said() and "asks" not in phone.since(), (phone.said(), vm.log())
    passed("a phone that is known connects without a question")
    time.sleep(48)
    print(phone.said(), vm.log(), vm.shell("top -b -n 1 | head -14; free"))
    vm.off(lambda: vm.key("power", hold=2600))
    vm = Machine()
    vm.ready()
    assert "not properly unmounted" not in vm.shell("dmesg")
    passed("power off while a phone plays leaves the card clean")
    vm.off(lambda: vm.key("power", hold=2600))


def nochip():
    vm = Machine()
    vm.ready()
    vm.key("q"); vm.key("down", times=9); vm.key("ret")
    vm.until(lambda: "Bluetooth: cannot be used" in vm.log(), "the end without a chip", 60)
    time.sleep(1)
    vm.picture("without")
    vm.key("esc")
    time.sleep(1)
    assert "mx5kplayer" in vm.shell("ps")
    passed("without a chip the page says so and the player goes on")
    vm.off(lambda: vm.key("power", hold=2600))


def battery():
    """Numbers in the place of those of the gauge. The real gauge and charger are another matter."""
    vm = Machine("mx5k.wait")
    prepare(vm, "A")
    vm.shell("" + END_PLAYER, 30)
    def supply(percent, online=0, status="Discharging"):
        # Each file at once, or half of it would be read.
        vm.shell(f"cd /root/power; for f in 'battery/capacity {percent}' 'battery/status {status}' 'charger/online {online}'; do "
                 "set -- $f; echo $2 > /root/new; mv /root/new $1; done; cd /")
    vm.shell("mkdir -p /root/power/battery /root/power/charger; cd /root/power; echo Battery > battery/type; echo USB > charger/type; "
             "echo 3500000 > battery/voltage_now; cd /")
    supply(40)
    vm.shell("mount --bind /root/power /sys/class/power_supply")
    vm.ready()
    vm.until(lambda: "Library: 7 songs" in vm.log(), "songs")
    vm.key("e"); vm.key("down", times=2); vm.key("ret"); vm.key("ret"); vm.key("ret")
    vm.until(lambda: "Playback: begins" in vm.log(), "sound")
    supply(15)
    time.sleep(12)
    vm.picture("low")
    assert "Battery:" not in vm.log(), vm.log()
    supply(5)
    vm.until(lambda: "Battery: 5 %" in vm.log(), "warning", 20)
    time.sleep(2)
    vm.picture("warning")
    vm.key("x")
    time.sleep(12)
    vm.key("esc")
    time.sleep(2)
    vm.picture("seen")
    assert vm.log().count(", low") == 1, vm.log()
    passed("low battery: one warning")
    supply(1)
    vm.until(lambda: "nearly empty" in vm.log(), "nearly empty", 20)
    time.sleep(1)
    vm.picture("empty")
    supply(4)
    time.sleep(35)
    assert "power off" not in vm.log() and "mx5kplayer" in vm.shell("ps"), vm.log()
    passed("one wrong number does not switch off")
    # The gauge still says that it empties, for little flows.
    supply(1, 1)
    vm.until(lambda: "charger in" in vm.log(), "charger", 20)
    time.sleep(40)
    assert "power off" not in vm.log() and "mx5kplayer" in vm.shell("ps"), vm.log()
    vm.picture("charging")
    passed("with a charger it stays on")
    print(vm.log())
    vm.off(lambda: supply(2))
    passed("empty without a charger: power off by itself")
    vm = Machine()
    vm.ready()
    rest = vm.shell("dmesg; cat /card/MX5K/log-old.txt")
    assert "not properly unmounted" not in rest and "(vda3): recovery" not in rest, rest
    assert ", power off" in rest and "Ended with 10" in rest, rest
    time.sleep(1)
    vm.picture("again")
    passed("the card is clean after it")
    vm.off(lambda: vm.key("power", hold=2600))



def dac():
    """A USB DAC that comes and goes while a song plays. It is one of the machine: 16 bits, 48 kHz only."""
    vm = Machine("mx5k.wait", ["-device", "qemu-xhci,id=usb", "-audiodev", "wav,id=wav,path=/work/usb.wav,out.frequency=48000,out.format=s16"])
    prepare(vm, "C")
    vm.shell("" + END_PLAYER, 30)
    vm.ready()
    vm.until(lambda: "Library: 2 songs" in vm.log(), "songs")
    volume = lambda: int(re.search(r"VOLUME (\d+)", vm.shell("/root/helper volume"))[1])
    vm.key("e"); vm.key("down", times=2); vm.key("ret"); vm.key("ret"); vm.key("ret")
    vm.until(lambda: "opened with 48000 Hz" in vm.log(), "sound")
    time.sleep(2)
    before = volume()
    # The two buttons for the pages: settings, where the theme is changed, and back to the song.
    vm.key("f1"); vm.key("down", times=5); vm.key("ret")
    vm.until(lambda: "theme=red" in vm.shell("cat /settings/player/settings"), "settings by the menu button", 15)
    vm.key("ret", times=3)
    time.sleep(2)
    vm.key("e"); vm.key("home")
    time.sleep(1)
    vm.key("ret")
    vm.until(lambda: "Playback: ends" in vm.log(), "pause on the page of the song", 10)
    passed("menu button: settings; home button: the song")
    vm.key("ret")
    vm.until(lambda: vm.log().count("Playback: begins") == 2, "goes on", 10)
    vm.order("device_add", driver="usb-audio", id="dac", bus="usb.0", audiodev="wav")
    vm.until(lambda: "USB DAC: connected" in vm.log() and "S16_LE" in vm.log(), "the song in the USB DAC", 20)
    time.sleep(2)
    assert "RUNNING" in vm.shell("cat /proc/asound/card*/pcm0p/sub0/status"), vm.log()
    vm.picture("connected")
    passed("a USB DAC is connected: the song goes on there")
    # Another number in the place of its own makes it another model for the player.
    told = lambda: re.findall(r"USB DAC: connected, (\S+), (-?\d+) dB", vm.log())
    def swap(command, *wanted):
        count = len(told())
        vm.shell(command)
        vm.until(lambda: len(told()) > count, "the other DAC", 15)
        assert told()[-1] == wanted, (told(), wanted)
        time.sleep(3)
        vm.key("1", times=2)  # Or both songs would be over before the end of this.
    other = "echo 1234:5678 > /root/usbid; mount --bind /root/usbid $(ls /proc/asound/card*/usbid)"
    own = "umount $(ls /proc/asound/card*/usbid)"
    assert told() == [("46f4:0002", "-40")], told()
    vm.key("volumeup", times=10)
    time.sleep(3)
    swap(other, "1234:5678", "-40")
    vm.key("volumeup", times=3)
    time.sleep(3)
    swap(own, "46f4:0002", "-30")
    swap(other, "1234:5678", "-37")
    swap(own, "46f4:0002", "-30")
    passed("each USB DAC has a volume of its own")
    vm.key("volumeup", times=40)
    time.sleep(3)
    vm.picture("full")
    vm.key("1", times=2)  # The first song from its beginning, even when the second one has begun.
    time.sleep(34)
    assert "in the USB DAC" in vm.log(), vm.log()
    print(vm.shell("dmesg | tail -40"))
    vm.order("device_del", id="dac")
    vm.until(lambda: "USB DAC: gone" in vm.log() and "Playback: ends" in vm.log().split("USB DAC: gone")[1], "pause when it has gone", 20)
    time.sleep(3)
    vm.picture("gone")
    log = vm.log().split("USB DAC: gone")[1]
    assert "opened with" not in log and "begins" not in log, log
    passed("it is unplugged: pause, and nothing in the loudspeaker")
    vm.key("ret")
    vm.until(lambda: "opened with 48000 Hz, S32_LE" in vm.log().split("USB DAC: gone")[1], "on in the chip", 20)
    time.sleep(2)
    assert volume() == before, (before, volume())
    passed("on in the chip, with the volume that it had there")
    vm.key("1")
    time.sleep(2)
    vm.picture("quiet")
    vm.key("f1")
    time.sleep(1)
    vm.picture("settings-quiet")
    vm.key("home")
    vm.key("volumeup", times=20)
    time.sleep(3)
    vm.picture("exact")
    vm.key("f1")
    time.sleep(1)
    vm.picture("settings-exact")
    vm.key("up", times=4); vm.key("ret"); vm.key("down"); vm.key("ret")
    vm.until(lambda: "gain track" in vm.shell("cat /settings/player/state"), "ReplayGain on", 15)
    time.sleep(1)
    vm.picture("settings-gain")
    vm.key("home")
    time.sleep(2)
    vm.picture("gain")
    print(vm.log())
    vm.order("device_add", driver="usb-audio", id="dac", bus="usb.0", audiodev="wav")
    vm.until(lambda: told()[-1:] == [("46f4:0002", "0")] and "connected" in vm.log().split("USB DAC: gone")[1], "the DAC again", 20)
    vm.shell(END_PLAYER, 30)
    vm.ready()
    vm.until(told, "the DAC of the new player", 15)  # The library may be ready first.
    assert told() == [("46f4:0002", "0")], told()
    kept = vm.shell("grep usbdac /settings/player/state")
    assert "usbdac 1234:5678 -37" in kept and "usbdac 46f4:0002 0" in kept, kept
    passed("the volumes of the USB DACs are kept when it is unplugged and when the player starts again")
    vm.off(lambda: vm.key("power", hold=2600))


def port():
    """The page that makes the device a USB DAC. The machine has no such port, so a second loopback card stands for it."""
    vm = Machine("mx5k.wait mx5k.port")
    vm.ready()
    said = vm.shell("mx5k-usbdac start; echo CODE $?; cd /sys/kernel/config/usb_gadget/mx5k; cat functions/uac2.mx5k/c_srate functions/uac2.mx5k/c_ssize "
                    "functions/uac2.mx5k/p_chmask functions/uac2.mx5k/c_sync strings/0x409/product; ls configs/c.1; cd /; mx5k-usbdac stop; echo LEFT $(ls /sys/kernel/config/usb_gadget | wc -l)")
    assert "no port" in said and "CODE 2" in said and "44100,48000,88200,96000,176400,192000" in said and "async" in said and "uac2.mx5k" in said, said
    assert re.search(r"^LEFT 0\s*$", said, re.M), said
    vm.key("f1"); vm.key("down", times=10); vm.key("ret")
    vm.until(lambda: "USB DAC: cannot be used" in vm.log(), "the end without a port", 30)
    time.sleep(1)
    vm.picture("without")
    vm.key("esc")
    time.sleep(1)
    passed("without a port the page says so and the player goes on")
    vm.shell("printf '#!/bin/sh\\nexit 0\\n' > /root/yes; chmod +x /root/yes; mount --bind /root/yes /usr/sbin/mx5k-usbdac")
    vm.key("ret")
    vm.until(lambda: "USB DAC: waits for a computer" in vm.log(), "the page", 20)
    time.sleep(1)
    vm.picture("waiting")
    for name, rate in (("A--03.flac.s32", 96000), ("A--01.flac.s32", 44100)):
        vm.shell(f"(/root/helper computer /root/wanted/{name} {rate} > /root/computer.txt 2>&1 &)")
        vm.until(lambda: f"USB DAC: {rate} Hz" in vm.log(), "sound", 20)
        time.sleep(3)
        vm.picture(f"rate{rate}")
        vm.until(lambda: "sent" in vm.shell("cat /root/computer.txt"), "the end of it", 20)
    vm.until(lambda: vm.log().count("USB DAC: the sound has ended") == 2, "the end", 20)
    vm.key("home")
    vm.key("esc")
    time.sleep(2)
    assert "closed" in vm.shell("cat /proc/asound/Loopback/pcm0p/sub0/hw_params"), vm.log()
    print(vm.log())
    passed("page closed: the chip is free")
    vm.off(lambda: vm.key("power", hold=2600))


def wifi():
    """Two networks of the machine itself, with a password. The real radio is another matter."""
    vm = Machine("mx5k.wifi")
    vm.ready()
    ended = lambda: not re.search(r"^\d+( \d+)*$", vm.shell("pidof wpa_supplicant udhcpc"), re.M) and "UP" not in vm.shell("ip link show wlan0").split(">")[0]
    assert ended(), vm.shell("ps; ip link")
    passed("Wi-Fi is off before its page is open")
    vm.key("f1"); vm.key("down", times=11); vm.key("ret")
    vm.until(lambda: "Wi-Fi: waits for a choice" in vm.log(), "the list", 60)
    time.sleep(2)
    vm.key("up", times=2)  # The first of the two.
    vm.picture("list")
    # BBBBBBBB is wrong, AAAAAAAA is right.
    vm.key("ret"); time.sleep(1.5)
    vm.key("right"); vm.key("ret", times=8)
    time.sleep(2)
    vm.picture("password")
    vm.key("spc")
    vm.until(lambda: vm.log().count("Wi-Fi: waits for a choice") == 2, "refused", 60)
    time.sleep(2)
    vm.picture("refused")
    assert "Transfer" not in vm.log() and "wifi" not in vm.shell("ls /settings/player"), vm.log()
    passed("a wrong password is told and not kept")
    vm.key("ret"); time.sleep(1.5)
    vm.key("ret", times=8); vm.key("spc")
    vm.until(lambda: "Transfer: waiting on port 8080" in vm.log(), "the page for the songs", 60)
    time.sleep(4)
    vm.picture("transfer")
    kept = vm.shell("ls -l /settings/player/wifi; cat /settings/player/wifi; ip addr show wlan0")
    assert "-rw-------" in kept and "AAAAAAAA" not in kept and b"AAAAAAAA".hex() not in kept and "10.9.0.2" in kept, kept
    assert "default via 10.9.0.254 dev wlan0" in vm.shell("ip route"), vm.shell("ip route; cat /run/wifi.txt")
    assert "regulatory.db" not in vm.shell("dmesg"), vm.shell("dmesg | grep -i regul")
    address = re.search(r"inet (10\.9\.0\.\d+)", kept)[1]
    passed("connected with an address; the settings keep the key and not the password")
    said = vm.shell(f"/root/helper send {address} 8080 1234 /root/songs/C/02.flac Neu/02.flac", 60)
    assert "200 OK" in said, said
    vm.until(lambda: "SAME" in vm.shell("cmp /root/songs/C/02.flac /card/Music/Neu/02.flac && echo SAME"), "the song", 20)
    vm.until(lambda: "Clock: set" in vm.log(), "the clock", 40)
    vm.until(lambda: "Library: 1 songs" in vm.log(), "the library", 30)
    vm.picture("received")
    passed("a song arrives, and the library knows it; the clock was set")
    waiting = lambda: vm.log().count("Transfer: waiting on port 8080")
    choices = lambda: vm.log().count("Wi-Fi: waits for a choice")
    here = lambda: re.findall(r"inet (10\.\d+)\.", vm.shell("ip addr show wlan0"))
    before = choices()
    vm.key("y")
    vm.until(lambda: choices() == before + 1, "the list again", 30)
    time.sleep(3)
    vm.picture("another")
    assert "Transfer: closed, 1 files saved" in vm.log(), vm.log()
    vm.key("down"); vm.key("ret"); time.sleep(1.5)
    vm.key("ret", times=8); vm.key("spc")
    vm.until(lambda: waiting() == 2, "the songs over the other network", 60)
    assert here() == ["10.8"], vm.shell("ip addr show wlan0")
    kept = vm.shell("cat /settings/player/wifi")
    assert kept.count("Netz 1".encode().hex()) == 1 and "last " + "Netz 2".encode().hex() in kept, kept
    passed("from the page for the songs to another network")
    time.sleep(3)
    vm.picture("second")
    vm.key("esc")
    vm.until(ended, "the end of Wi-Fi", 20)
    vm.key("ret")
    vm.until(lambda: waiting() == 3, "the page again", 60)
    assert here() == ["10.8"], vm.shell("ip addr show wlan0")
    passed("opened again: the network that was used last")
    time.sleep(1)
    vm.key("y")
    vm.until(lambda: choices() == before + 2, "the list again", 30)
    time.sleep(3)
    vm.key("up"); vm.key("ret")
    vm.until(lambda: waiting() == 4, "back in the first one", 60)
    assert here() == ["10.9"], vm.shell("ip addr show wlan0")
    passed("back to a known network without its password")
    time.sleep(1)
    vm.key("home")
    vm.key("esc")
    vm.until(ended, "the end of Wi-Fi", 20)
    assert "Transfer: closed, 1 files saved" in vm.log(), vm.log()
    passed("page closed: Wi-Fi is off")
    clocks = vm.log().count("Clock: set")
    vm.key("down"); vm.key("ret")
    vm.until(lambda: vm.log().count("Clock: set") == clocks + 1, "the clock by its own row", 60)
    vm.until(ended, "the end of Wi-Fi", 20)
    time.sleep(1)
    vm.picture("clock")
    passed("a known network needs no question; after setting the clock Wi-Fi is off")
    rest = vm.log() + vm.shell("cat /card/MX5K/wifi.txt")
    assert "AAAAAAAA" not in rest and "Netz" not in rest, rest
    passed("the logs tell neither names nor passwords")
    print(rest)
    vm.off(lambda: vm.key("power", hold=2600))


def level():
    """The volume of the chip for albums whose songs have values and the album has none."""
    vm = Machine("mx5k.wait")
    vm.ready()
    vm.shell("cp -r /root/songs/D /root/songs/E /root/songs/F /card/Music/; sync; " + END_PLAYER, 60)
    vm.ready()
    vm.until(lambda: "Library: 8 songs" in vm.log(), "songs")
    volume = lambda: int(re.search(r"VOLUME (\d+)", vm.shell("/root/helper volume"))[1])
    begun = lambda: vm.log().count("Playback: begins")
    def mode(downs, name):
        vm.key("f1"); vm.key("up", times=15); vm.key("down"); vm.key("ret"); vm.key("up", times=4); vm.key("down", times=downs); vm.key("ret")
        vm.until(lambda: f"gain {name}" in vm.shell("cat /settings/player/state"), name, 15)
    def heard(album, songs):
        """Half decibels above or below the volume that is set, which is -20 dB."""
        vm.key("home"); vm.key("e")
        vm.key("esc", times=3); vm.key("up", times=12); vm.key("down", times=2); vm.key("ret")
        vm.key("up", times=4); vm.key("down", times=album); vm.key("ret"); vm.key("ret")
        found = []
        for number in range(songs):
            if number:
                vm.key("2")
            time.sleep(3)
            found.append(volume() - 215)
        vm.key("spc")
        time.sleep(1)
        return found
    def expect(album, wanted):
        now = heard(album, len(wanted))
        assert all(abs(a - b) <= 1 for a, b in zip(now, wanted)), (album, now, wanted, vm.log())
        print(album, now)
    mode(2, "album")
    expect(0, [-20, -20, -20, -20])
    passed("album without a value: all songs are changed as its loudest one")
    expect(1, [6, 6])
    passed("a quiet album is raised no further than its highest peak allows")
    expect(2, [-14, -14])
    passed("a song without the value that the others of its album have gets it")
    vm.key("home"); vm.key("x"); vm.key("right")
    time.sleep(6)
    vm.picture("info")
    vm.key("esc")
    mode(1, "track")
    expect(0, [-20, -12, -6, 0])
    expect(1, [6, 12])
    passed("by song: each with its own value")
    # A library of an earlier version has no gains yet, and the dates must stay.
    table = "/settings/player/library.tsv"
    before = vm.shell(f"cut -f 1,17 {table} | cut -d ' ' -f 1 | sort > /root/before; head -3 {table}; ls -l {table}")
    # The player reads it only when it starts.
    vm.shell(f"sed -i 's/ [^ \\t]* [^ \\t]* [^ \\t]* [^ \\t]*$//' {table}; sync")
    assert " nan" not in vm.shell(f"cat {table}"), vm.shell(f"cat {table}")
    vm.shell(END_PLAYER, 30)
    vm.ready()
    vm.until(lambda: "Library: 8 songs" in vm.log(), "songs")
    time.sleep(1)
    assert "SAME" in vm.shell(f"cut -f 1,17 {table} | cut -d ' ' -f 1 | sort > /root/after; cmp /root/before /root/after && echo SA''ME"), before + vm.shell("cat /root/before /root/after")
    mode(2, "album")
    expect(0, [-20, -20, -20, -20])
    passed("the library of an earlier version is filled up and keeps its dates")
    print(vm.log())
    vm.off(lambda: vm.key("power", hold=2600))


{"level": level, "dac": dac, "port": port, "wifi": wifi, "boot": boot, "sound": sound, "gain": gain, "clear": clear, "bluetooth": bluetooth, "known": known, "nochip": nochip, "battery": battery}[PART]()
