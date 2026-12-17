# ReplayGain library integration

For the current write path and runtime conditions, see [ReplayGain preflight](replaygain-preflight.md). This page records the preceding UI integration.

The existing playback ReplayGain setting remains independent. Library actions scan
the selected MPD URIs and show per-track measurements and any protected tags.
Select a song, album or folder, open the Y menu and select ReplayGain. On the
GKD, B confirms and A returns or interrupts a scan. Left and right on the initial
screen adjust Linux nice priority. The scan does not impose a fixed CPU limit.
The scanner is rsgain 3.4. Album measurements use only the selected tracks in
each parent directory. A matching title and artist in another directory does
not contribute to the measurement.

Save requires the user to select the save action on the preview and confirm on
a second screen. The worker checks the actual media format, protects existing
ReplayGain and related normalization tags, and excludes WAV and ADTS AAC from
tag writing. FLAC, MP3, Ogg Vorbis and M4A were checked on generated copies.
PCM comparison decodes the first audio stream to f64 so that signed 24-bit and
32-bit PCM samples can be compared without truncation. Recognized metadata,
pictures and the replacement's ownership, mode, access/modification times and
extended attributes are verified before publishing. Status shows MPD rescan
request failures separately from failed tag writes. A rescan request is scoped
to the changed URI and forces a reinspection even though mtime is preserved.

## Save and recovery

The worker uses a per-library service lock in the private ReplayGain directory.
It also acquires a file lock, fingerprints each input and requires that the
target be absent from the MPD queue and current song. Transport and queue
controls in this UI are inactive in the modal overlay. Avoid other MPD clients
during a save. MPD provides no atomic exclusion between its queue and a file
operation, and external writers need to honor the lock. A fingerprint and file
hash are checked again just before the exchange, and the pre-existing inode is
checked after the exchange before it is discarded.

The temporary file lives in a private directory next to the original. Publication
requires Linux RENAME_EXCHANGE on the underlying filesystem. Unsupported
filesystems are rejected by the operation. Reports and a pending journal are
written to the private ReplayGain state directory. The journal contains the
original hash, URI and path to the temporary copy. Interrupted or ambiguous
cases block further saves. Recovery at app start reports such cases and keeps
both candidates. An operator should stop other writers, compare both
candidates with the recorded hash and check tags before restoring or releasing
the journal. Journal presence alone does not establish whether the exchange
occurred. Filesystem metadata durability under sudden power loss was not
certified. No automatic repair of uncertain replacements is attempted.

## Build and tests

Run `scripts/build-replaygain-ui.sh` with the established Buildroot build area
and a new `replaygain-ui-*` directory under that area. It builds the AArch64 UI
and worker packages using Buildroot 2026.08.2, the existing container lock,
FFmpeg 6.1.5 with the f64 PCM encoder, rsgain 3.4, Python 3.14.10 and Mutagen 1.47.0.
The service adds the worker only when the package is installed. Logs for the
host build and tests are in the separate ReplayGain UI build directory.

`scripts/test-replaygain-ui.py` works on copied fixtures and launches only a
private MPD with a null audio output. It checks stale scans, an edit at the
exchange, low space, active queue entries, scanner interruption, parent death,
and worker death during staged tag editing. `scripts/test-replaygain-controller.py`
injects SDL controller input in QEMU. This provides coverage of the application
event path with no physical device attached. The existing format and media
asset licenses continue to apply. Build inputs include rsgain under BSD-2-Clause,
Mutagen under GPL-2.0-or-later and Python under the PSF license. The Buildroot
FFmpeg package and effective configure flags govern its redistribution terms.
This package build does not certify release readiness.

The emulated controller traversed all three menu entries (track, album, folder)
and completed preview and explicit save. Buildroot's AArch64 target decoder
produced matching full-length f64 PCM hashes for a 24-bit 96 kHz FLAC and a
32-bit 48 kHz FLAC before and after a tag-only write. The host protection suite
also compared complete media in all four supported formats.

In a mixed run using QEMU user-mode rsgain and the host decoder, six synthetic
tracks provided 475 seconds of audio. The file set included CD-quality FLAC,
240 seconds of 24-bit 96 kHz FLAC, 32-bit FLAC, MP3, Ogg Vorbis and AAC/M4A.
Track and grouped album analysis took 49.24 seconds (9.65 times realtime).
CPU time was 49.26 seconds, approximately one logical CPU, and the maximum
child RSS was 29,116 KiB. Verified saves for all six copies took 1.51 seconds
with the native verification decoder. These are host and emulator results.
