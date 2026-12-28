"""Makes the songs of the test in /work/songs and, for each, its samples as the chip has to get them. Runs in a container with ffmpeg."""
from pathlib import Path
import random
import struct
import subprocess

SONGS = Path("/work/songs")
WANTED = Path("/work/wanted")


def run(*args):
    subprocess.run([str(a) for a in args], check=True)


def song(name, rate, bits, seconds, *codec, album, track, channels=2, level=0.4, tags=()):
    """Noise, so that each place in it is the only one of its kind."""
    dice = random.Random(name)
    count = int(rate * seconds) * channels
    top = int(level * 2 ** (bits - 1))
    size = 2 if bits == 16 else 4
    values = [dice.randint(-top, top) << (0 if bits == 16 else 8) for _ in range(count)]
    raw = struct.pack(f"<{count}{'h' if size == 2 else 'i'}", *values)
    path = SONGS / album / name
    path.parent.mkdir(parents=True, exist_ok=True)
    WANTED.mkdir(exist_ok=True)
    data = Path("/tmp/raw")
    data.write_bytes(raw)
    meta = [x for tag in (f"title={path.stem}", "artist=試験", f"album={album}", f"track={track}", *tags) for x in ("-metadata", tag)]
    run("ffmpeg", "-nostdin", "-y", "-v", "error", "-f", "s16le" if size == 2 else "s32le", "-ar", rate, "-ac", channels, "-i", data, *codec, *meta, path)
    shift = 16 if bits == 16 else 0
    out = [v << shift for v in values]
    if channels == 1:
        out = [v for v in out for _ in (0, 1)]
    (WANTED / f"{album}--{name}.s32").write_bytes(struct.pack(f"<{len(out)}i", *out))


FLAC16 = ("-c:a", "flac", "-sample_fmt", "s16")
FLAC24 = ("-c:a", "flac", "-sample_fmt", "s32", "-bits_per_raw_sample", "24")
song("01.flac", 44100, 16, 6, *FLAC16, album="A", track=1)
song("02.flac", 44100, 16, 6, *FLAC16, album="A", track=2, level=0.2)
song("03.flac", 96000, 24, 6, *FLAC24, album="A", track=3)
song("04.flac", 192000, 24, 5, *FLAC24, album="A", track=4)
song("05.m4a", 48000, 24, 6, "-c:a", "alac", "-sample_fmt", "s32p", "-bits_per_raw_sample", "24", album="A", track=5)
song("06.wav", 48000, 24, 6, "-c:a", "pcm_s24le", album="A", track=6)
song("07.flac", 44100, 16, 5, *FLAC16, album="A", track=7, channels=1)
# For a USB DAC with 16 bits at 48 kHz.
song("01.flac", 48000, 16, 30, *FLAC16, album="C", track=1)
song("02.flac", 48000, 16, 20, *FLAC16, album="C", track=2)
# For ReplayGain: each kind of file.
kinds = {"1.flac": FLAC16, "2.mp3": ("-c:a", "libmp3lame", "-id3v2_version", "3"), "3.m4a": ("-c:a", "aac"), "4.ogg": ("-c:a", "libvorbis"),
         "5.opus": ("-c:a", "libopus"), "6.wav": ("-c:a", "pcm_s16le"), "7.aiff": ("-c:a", "pcm_s16be", "-write_id3v2", "1"),
         "8.m4a": ("-c:a", "alac")}
for number, (name, codec) in enumerate(kinds.items(), 1):
    song(name, 48000, 16, 4, *codec, album="B", track=number, level=0.05 * number, tags=("genre=雑音",))
# Albums as JRiver leaves them: values for the songs and none for the album.
def tagged(album, number, gain, peak, *more):
    tags = ([f"replaygain_track_gain={gain} dB"] if gain else []) + ([f"replaygain_track_peak={peak}"] if peak else [])
    song(f"{number:02}.flac", 48000, 16, 12, *FLAC16, album=album, track=number, tags=(*tags, *more))
tagged("D", 1, "-10.00", "1.000000")
tagged("D", 2, "-6.00", "0.900000")
tagged("D", 3, None, "0.500000", "Volume Level (ReplayGain)=-3")
tagged("D", 4, None, None)
tagged("E", 1, "6.00", "0.700000")
tagged("E", 2, "9.00", "0.500000")
tagged("F", 1, "-9.00", "1.000000", "replaygain_album_gain=-7.00 dB", "replaygain_album_peak=1.000000")
tagged("F", 2, "-5.00", "1.000000")
print("songs made")
