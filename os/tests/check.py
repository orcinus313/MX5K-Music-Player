"""Compares what came out of the virtual machine with the songs. usage: check.py <sound|gain>. Needs ffmpeg."""
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

WORK = Path("/work")
OUT = WORK / "out"


def passed(label):
    print("PASS", label, flush=True)


def sound():
    number = lambda p: int(p.name.split("-")[1])
    given = sorted(OUT.glob("given-*"), key=number)
    print([(p.name, p.stat().st_size // 8) for p in given])
    pieces = {p: p.read_bytes() for p in given}
    found = {}
    for song in sorted((WORK / "wanted").glob("A--*")):
        want = song.read_bytes()
        rate = {"03": 96000, "04": 192000, "05": 48000, "06": 48000}.get(song.name[3:5], 44100)
        for part, data in pieces.items():
            # The whole song, from its first sample to its last one.
            if part.name.endswith(f"-{rate}") and (at := data.find(want)) >= 0:
                assert at % 8 == 0
                found[song.name] = (part.name, at // 8, (at + len(want)) // 8)
                print(f"{song.name}: {len(want) // 8} frames, all of them in {part.name} from frame {at // 8}")
                break
        else:
            raise AssertionError(f"{song.name} was not given to the driver as it is")
    passed("every sample of 16 and 24 bits at 44.1, 48, 96 and 192 kHz is given to the driver as it is in the file")
    for one, other in (("A--01.flac.s32", "A--02.flac.s32"), ("A--05.m4a.s32", "A--06.wav.s32")):
        assert found[one][0] == found[other][0] and found[one][2] == found[other][1], (found[one], found[other])
    passed("songs of the same rate follow each other without a gap of one sample")
    # Silence behind the last song before the chip is closed, so that no driver can cut its end.
    for name in ("A--02.flac.s32", "A--03.flac.s32", "A--04.flac.s32", "A--06.wav.s32"):
        part, _, end = found[name]
        rest = pieces[OUT / part][end * 8:]
        assert len(rest) // 8 >= int(part.split("-")[2]) // 25 and not any(rest), (name, len(rest))
    passed("silence behind the last song before the chip is closed")


def probe(path):
    text = subprocess.run(["ffprobe", "-v", "error", "-show_format", "-show_streams", "-of", "json", path], capture_output=True, text=True, check=True).stdout
    data = json.loads(text)
    tags = {}
    for part in [data["format"], *data["streams"]]:
        tags.update({k.upper(): v for k, v in part.get("tags", {}).items()})
    return tags


def hidden(path):
    """The ID3 tags in a WAV file, which the old ffmpeg here does not look for: put before the sound of an MP3 file."""
    data = path.read_bytes()
    assert data[:4] == b"RIFF" and struct.unpack("<I", data[4:8])[0] == len(data) - 8
    at = 12
    while at < len(data):
        name, size = data[at:at + 4], struct.unpack("<I", data[at + 4:at + 8])[0]
        if name.upper() == b"ID3 ":
            Path("/tmp/id3.mp3").write_bytes(data[at + 8:at + 8 + size])
            subprocess.run(["ffmpeg", "-nostdin", "-y", "-v", "error", "-i", WORK / "songs/B/2.mp3", "-map", "0:a", "-c", "copy", "-map_metadata", "-1",
                                   "-id3v2_version", "0", "-write_xing", "0", "-f", "mp3", "/tmp/bare.mp3"], check=True)
            with open("/tmp/id3.mp3", "ab") as file:
                file.write(Path("/tmp/bare.mp3").read_bytes())
            return probe("/tmp/id3.mp3")
        at += 8 + size + size % 2
    raise AssertionError(f"{path.name}: no ID3")


def samples(path):
    return subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-i", path, "-map", "0:a", "-f", "md5", "-"], capture_output=True, text=True, check=True).stdout


def loudness(paths):
    """By the meter of ffmpeg, which is another one than that of the player."""
    chain = "".join(f"[{i}:a]" for i in range(len(paths))) + f"concat=n={len(paths)}:v=0:a=1,ebur128"
    text = subprocess.run(["ffmpeg", "-nostdin", "-hide_banner", *[x for p in paths for x in ("-i", p)], "-filter_complex", chain, "-f", "null", "-"],
                          capture_output=True, text=True, check=True).stderr
    return float(re.findall(r"I:\s+(-?[\d.]+) LUFS", text)[-1])


def gain():
    paths = sorted((OUT / "written").iterdir())
    assert len(paths) == 8, paths
    whole = loudness(paths)
    ours = {"REPLAYGAIN_TRACK_GAIN", "REPLAYGAIN_TRACK_PEAK", "REPLAYGAIN_ALBUM_GAIN", "REPLAYGAIN_ALBUM_PEAK", "R128_TRACK_GAIN", "R128_ALBUM_GAIN"}
    for path in paths:
        original = WORK / "songs/B" / path.name
        assert samples(path) == samples(original), f"{path.name}: the sound has changed"
        now, before = probe(path), probe(original)
        rest = {k: v for k, v in now.items() if k not in ours}
        assert rest == before, (path.name, rest, before)
        if path.suffix == ".wav":
            inside = hidden(path)
            assert all(inside.get(k) == before[k] for k in ("TITLE", "ARTIST", "ALBUM", "TRACK", "GENRE")), (inside, before)
            now.update(inside)
        if path.suffix == ".opus":
            track, album = (int(now[f"R128_{k}_GAIN"]) / 256 + 5 for k in ("TRACK", "ALBUM"))
        else:
            track, album = (float(now[f"REPLAYGAIN_{k}_GAIN"].split()[0]) for k in ("TRACK", "ALBUM"))
        one = loudness([path])
        print(f"{path.name}: song {track:+.2f} dB (ffmpeg {-18 - one:+.1f}), album {album:+.2f} dB (ffmpeg {-18 - whole:+.1f})")
        assert abs(track - (-18 - one)) < 0.15 and abs(album - (-18 - whole)) < 0.25, path.name
    passed("sound and other tags unchanged, gains as another meter finds them")



def known():
    """The tone of the phone in what was given to the driver: its frequency, what else is there, and gaps."""
    import cmath
    import math
    seen = set()
    for path in sorted(OUT.glob("given-*"), key=lambda p: int(p.name.split("-")[1])):
        rate = int(path.name.split("-")[2])
        data = path.read_bytes()
        frames = len(data) // 8
        print(path.name, frames / rate, "s")
        if frames < rate * 15:
            continue
        first = 8 * rate  # The volume and the rate have settled.
        size = rate // 10
        for side, hertz in ((0, 1000), (1, 1500)):
            samples = [v / 2 ** 31 for v in struct.unpack(f"<{frames * 2}i", data[: frames * 8])[side::2]]
            levels, phases, rests, off = [], [], [], 0
            for at in range(first, frames - rate, size):
                part = samples[at:at + size]
                # Its pitch in this tenth, from its two halves: a slow change of the rate is no noise.
                turn = [cmath.exp(-2j * math.pi * hertz * i / rate) for i in range(size)]
                half = [sum(a * b for a, b in zip(part[k:k + size // 2], turn[k:k + size // 2])) for k in (0, size // 2)]
                off = cmath.phase(half[1] * half[0].conjugate()) / (math.pi * size / rate) if abs(half[0]) else 0
                turn = [cmath.exp(-2j * math.pi * (hertz + off) * i / rate) for i in range(size)]
                c = 2 / size * sum(a * b for a, b in zip(part, turn))
                rest = math.sqrt(sum((a - (c * b.conjugate()).real) ** 2 for a, b in zip(part, turn)) / size)
                levels.append(abs(c)); phases.append(off / hertz * 1e6); rests.append(rest / (abs(c) / math.sqrt(2) + 1e-9))
            quiet = sum(level < 0.4 for level in levels)
            rests.sort()
            steps = [sum(phases[i:i + 10]) / 10 for i in range(0, len(phases) - 9, 10)]  # Seconds.
            print(f"  {hertz} Hz: level {min(levels):.4f} to {max(levels):.4f}, quiet tenths {quiet} of {len(levels)}, rest {rests[len(rests) // 2]:.6f} "
                  f"in the middle, {rests[-1]:.6f} at most, rate off by {min(steps):.0f} to {max(steps):.0f} ppm")
            if len(levels) > 300:  # The long one without a pause.
                assert rests[len(rests) * 98 // 100] < 0.01 and not quiet, "not a clean tone"
                assert max(map(abs, steps)) < 800, "the pitch moves"
                seen.add(hertz)
    assert seen == {1000, 1500}, seen
    passed("the tone of the phone arrives clean, each side on its own")



def dac():
    """The song as the USB DAC got it: 16 bits of each sample."""
    want = (WORK / "wanted/C--01.flac.s32").read_bytes()
    count = len(want) // 4
    want = struct.pack(f"<{count}h", *(v >> 16 for v in struct.unpack(f"<{count}i", want)))
    given = sorted(OUT.glob("given-*"))
    print([(p.name, p.stat().st_size) for p in given])
    assert any(want in p.read_bytes() for p in given), "not given to the driver as it is"
    passed("every sample of 16 bits is given to the USB DAC as it is in the file")
    heard = (WORK / "usb.wav").read_bytes()
    print("in the USB DAC itself:", len(heard), "bytes, the whole song" if want in heard else "bytes, not the same or not without a gap")


def port():
    for name, rate in (("A--03.flac.s32", 96000), ("A--01.flac.s32", 44100)):
        want = (WORK / "wanted" / name).read_bytes()
        given = [p for p in OUT.glob("given-*") if p.name.endswith(f"-{rate}")]
        print([(p.name, p.stat().st_size // 8) for p in given])
        assert any(want in p.read_bytes() for p in given), f"{name} did not arrive as it is"
    passed("what a computer sends goes to the driver of the chip as it is, at its own rate")


{"dac": dac, "port": port, "sound": sound, "gain": gain, "known": known}[sys.argv[1]]()
