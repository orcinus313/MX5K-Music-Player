# MX5K Music Player

[日本語](README.md) | English

MX5K Music Player (FLAK ATTACK) is a local music player for handheld game consoles. It runs as a PortMaster app on ROCKNIX-based systems, plumOS and ZyperOS (GKD Pixel2), and KNULLI and MustardOS (TrimUI Brick). On a device that can connect to Wi-Fi, you can also transfer songs to it from the browser of a computer or phone. It uses the network only while that screen is shown.

**Note: it is meant for people who keep the tags of their music files in good order.**

It is made to work the same way on any device and system, and plays only through the standard output of the system (SDL2). Its submission to PortMaster is being prepared.

The edition for the iBasso DX150 is in a repository of its own, [MX5K-DX150](https://github.com/orcinus313/MX5K-DX150).

## Features

- Browse by album, artist, genre, folder, all songs and favorites
- Information about a song (X): its file, tags, ReplayGain values and the artist's albums. Hold X to delete the file
- Search with an on-screen keyboard, and playlists
- Plays FLAC, MP3, AAC/M4A, ALAC, Ogg Vorbis, Opus, WAV, AIFF and APE
- Volume by the ReplayGain tags (it never writes to your songs)
- Choose the music folder from the folders of the device, in Settings
- Japanese and English screens, four color themes (Standard, Black and Red, Sakura, Blue); A and B, X and Y can be swapped
- Screens from 640×480 to 1920×1080
- Turn off only the screen (hold SELECT), and turn it off after a time without buttons
- Pauses when headphones are unplugged (where the system reports it); a separate Player Volume for the speaker and headphones
- Save a screenshot (SELECT + R1)

## Using it

Installing and the controls are described in the user manual.

- [Manual (English)](mx5kplayer/port/README.md)

## Tested on

Tested on a GKD Pixel2 (plumOS, ZyperOS), TrimUI Brick (MustardOS, KNULLI), MANGMI AIR X (ROCKNIX) and Powkiddy X55 (ROCKNIX). The record (in Japanese) is in [mx5kplayer/device-test.md](mx5kplayer/device-test.md).

## Building

The player can be built with Docker and the source of FFmpeg. The steps are in [its manual](mx5kplayer/port/README.md#compile).

## Repository layout

| Path | Contents |
|---|---|
| `mx5kplayer/` | MX5K Player: source (SDL2, C++17), launcher, build, tests and manual |
| `os/` | MX5K OS: a system of its own that makes the GKD 350H Ultra a music player |
| `apps/`, `br2-external/`, `scripts/`, `docs/` | An earlier experiment with a dedicated microSD boot image (Buildroot), and its screens. Overview in [docs/buildroot-phase4a.md](docs/buildroot-phase4a.md) (in Japanese) |

## Use of AI

This player is developed with AI assistants (such as Claude Code). The program, the launch script, the automatic tests and the manuals were written by AI as directed by the author. The author decides what is built and tests it on real devices. It has been tested on the devices under "Tested on" and on no others.

## License

This repository is under the [MIT License](LICENSE). Patches to other software follow that software's license (for example, the patches in `br2-external/package/gkd-rsgain/` are BSD-2-Clause). Files that state a license at the top follow it.

The ZIP of MX5K Player includes FFmpeg (LGPL-2.1-or-later) and Noto Sans CJK JP (OFL-1.1).
