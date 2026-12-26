# MX5K Music Player

[日本語](README.md) | English

MX5K Music Player (FLAK ATTACK) is a local music player for handheld game consoles. It runs as a PortMaster app on ROCKNIX-based systems, plumOS and ZyperOS (GKD Pixel2), and KNULLI and MustardOS (TrimUI Brick). On a device that can connect to Wi-Fi, you can also transfer songs to it from the browser of a computer or phone. It uses the network only while that screen is shown.

**Note: it is meant for people who keep the tags of their music files in good order.**

## Two editions

| Edition | Folder | Contents |
|---|---|---|
| MX5K Player | [`mx5kplayer/`](mx5kplayer) | Rebuilt to work the same way on any device and system. It plays only through the standard output of the system (SDL2). Its submission to PortMaster is being prepared |
| Full edition | [`portmaster/`](portmaster) | Can play each song at its own sample rate, and through a USB DAC |

MX5K Player has four color themes (Standard, Black and Red, Sakura, Blue), plays APE, and can save a screenshot (SELECT + R1). The features and the table of tested devices below are those of the full edition.

## Features

- Browse by album, artist, genre, folder, all songs and favorites. A song chosen in an album or folder plays on to the end.
- Information about a song (X): its file, tags, ReplayGain values and the artist's albums. Hold X to delete the file
- Search with an on-screen keyboard (titles, artists, albums, folders and file names)
- Plays FLAC, MP3, AAC/M4A, ALAC, Ogg Vorbis, Opus, WAV and AIFF (the playback engine is Music Player Daemon)
- Choose the music folder from the folders of the device, in Settings
- Japanese and English screens; A and B can be swapped
- Switches by itself to a layout with larger text on small screens such as 640×480
- Turn off only the screen (hold SELECT), and turn it off after a time without buttons
- Pauses when headphones or a USB DAC are unplugged; separate volumes for the speaker and headphones
- On plumOS, a software volume in 30 steps of 1.8 dB, or the device's own system volume

## Using it

Installing and the controls are described in the user manual.

- MX5K Player: [Manual (English)](mx5kplayer/port/README.md)
- Full edition: [Manual (English)](portmaster/port/README.en.md), [説明書（日本語）](portmaster/port/README.md)

## Tested on

MX5K Player was tested on a GKD Pixel2 (plumOS, ZyperOS), TrimUI Brick (MustardOS, KNULLI), MANGMI AIR X (ROCKNIX) and Powkiddy X55 (ROCKNIX). The record (in Japanese) is in [mx5kplayer/device-test.md](mx5kplayer/device-test.md).

The status of the full edition:

| Device and system | Status |
|---|---|
| GKD PIXEL 2 (640×480), plumOS 0.1.5 | Tested on the device (USB DACs cannot be used: the system does not support them) |
| GKD PIXEL 2, iUX ROCKNIX | Screen, buttons and screen-off tested on the device |
| GKD PIXEL 2, ZyperOS | Playback, each song's own sample rate, volume buttons, pausing when headphones are unplugged, screen-off and quitting tested on the device (Now Playing shows "-" for the volume) |
| TrimUI Brick (1024×768), KNULLI Scarab | Playback, each song's own sample rate, buttons, screen-off, waking from sleep, pausing when headphones are unplugged and quitting tested on the device |
| MANGMI AIR X, ROCKNIX | Playback, buttons, volume buttons, the 16:9 screen, pausing when headphones are unplugged, screen-off and quitting tested on the device (the system fixes the output at 48 kHz) |
| Powkiddy X55, ROCKNIX | Playback (including one hour without a break), Wi-Fi transfer, screen-off (holding SELECT and the timer), sleep, plugging and unplugging headphones, and quitting tested on the device |
| TrimUI Brick, MustardOS | Playback, switching the music folder, buttons, plugging and unplugging headphones, starting with headphones in, waking from sleep (playback resumes by itself at once), the song information and deleting a file tested on the device. Screen-off is not available |
| GKD 350H Ultra | Not yet tested on the device |

The detailed test record of the full edition (in Japanese) is in [portmaster/README.md](portmaster/README.md).

## Building

MX5K Player can be built with Docker and the source of FFmpeg. The steps are in [its manual](mx5kplayer/port/README.md#compile).

The ZIP of the full edition is cross-built for arm64 in Ubuntu 22.04 under Docker. The steps, the list of patches and the tests are in [portmaster/README.md](portmaster/README.md) (in Japanese). The current steps expect the developer's local copies of the sources and the font.

## Repository layout

| Path | Contents |
|---|---|
| `mx5kplayer/` | MX5K Player: source (SDL2, C++17), launcher, build, tests and manual |
| `apps/gkd-dap-ui` | The screens of the full edition (SDL2, C++17) |
| `portmaster/` | The full edition: launcher, patches, build, tests and manuals |
| `br2-external/`, `scripts/`, `docs/` | An earlier experiment with a dedicated microSD boot image (Buildroot). Overview in [docs/buildroot-phase4a.md](docs/buildroot-phase4a.md) (in Japanese) |

## Use of AI

This player is developed with AI assistants (such as Claude Code). The program, the launch script, the patches to MPD, the automatic tests and the manuals were written by AI as directed by the author. The author decides what is built and tests it on real devices. It has been tested on the devices under "Tested on" and on no others.

## License

This repository is under the [MIT License](LICENSE). Patches to other software follow that software's license (`portmaster/patches/mpd/` is GPL-2.0-or-later, the patches in `br2-external/package/gkd-rsgain/` are BSD-2-Clause). Files that state a license at the top follow it.

The ZIP of MX5K Player includes FFmpeg (LGPL-2.1-or-later) and Noto Sans CJK JP (OFL-1.1).

The ZIP of the full edition includes Music Player Daemon (GPL-2.0-or-later), FFmpeg (LGPL-2.1-or-later), FLAC, libogg, libvorbis, libmpdclient (BSD), fmt (MIT) and Noto Sans CJK JP (OFL-1.1). The versions and URLs used are in [portmaster/sources.tsv](portmaster/sources.tsv).
