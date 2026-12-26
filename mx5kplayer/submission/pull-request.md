# Pull request to PortsMaster/PortMaster-New

Title: `New port: MX5K Player`

Only tick what is true on the day of the pull request. `TODO` marks what is still open.

---

## Game Information
- **New Port for**: MX5K Player (a music player)
- **URL**: https://github.com/orcinus313/MX5K-Music-Player (folder `mx5kplayer`)
- Testing Thread URL: TODO

## Authorship & Testing

- [ ] I wrote and understand this script/patch myself, or clearly marked which parts came from an AI assistant and reviewed them (TODO: after reading the launch script)
- [ ] I can explain every non-standard line in my launch script (TODO)

The application, the launch script and the README were written with an AI assistant (Claude Code), and tested by me on the devices below. It is a program of its own, not a port of someone else's code.

The lines of the launch script that are special to this port:
- `--font`, `--data`, `--games`: the font in the package, the folder for settings and playlists, and the folder of the card where the songs are looked for.
- `$GPTOKEYB2 "$BINARY" &` without an `.ini`: only for Select + Start. The player reads the gamepad through SDL.

SDL2 comes from the system. FFmpeg (LGPL, audio parts only) is linked into the player; the source and the build script are in the repository.

## Source

This port is (tick one):
- [x] An open-source game or engine, or the owner released the source code
- [ ] A clean-room reimplementation
- [ ] A static recompilation built from the player's own copy, on the device or the player's computer (no prebuilt recompiled binary)

- [x] The package contains no commercial game data, leaked code or console keys
- [ ] I read [AGENTS.md](../AGENTS.md) "What may be ported" and this port meets it (TODO: read it)

There are no songs in the package. The picture in the screenshot is a photo of my own.

## Submission Requirements

### CFW Tests

- [ ] AmberELEC (TODO: tester)
- [ ] dArkOS (TODO: tester)
- [x] muOS: TrimUI Brick
- [x] Knulli: TrimUI Brick
- ROCKNIX
-> [ ] Libmali (TODO: tester, or see which driver the X55 uses)
-> [ ] Panfrost (TODO: the same)
-> [ ] Adreno (Optional) (TODO: confirm the driver of the MANGMI AIR X)

ROCKNIX was tested on a Powkiddy X55 and a MANGMI AIR X. Also tested on a GKD Pixel2 with plumOS and ZyperOS.

### Resolution Tests
- [ ] 480x320 (not supported)
- [x] 640x480: GKD Pixel2
- [ ] 720x720 (only in an emulator)
- [x] Higher resolutions: 1024x768, 1280x720, 1920x1080
