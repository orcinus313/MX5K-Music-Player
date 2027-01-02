# Testing thread (PortMaster Discord, #testing-n-dev)

Title: `MX5K Player (music player)`

---

Hi! I would like to submit **MX5K Player**, a music player for your own files, made for buttons and small screens. Two music players, Rockbox and Audiofilus, are in PortMaster already, so I hope this one fits, too.

- Browse by album, artist, genre or folder; search, playlists, favorites
- No gaps between songs; the music goes on with the screen off
- FLAC, MP3, AAC/M4A, ALAC, Ogg Vorbis, Opus, WAV, AIFF, APE
- Songs: copy them to the SD card. Optional, on devices with Wi-Fi: send them from the browser of your PC or phone (file transfer, no streaming)
- English and Japanese

Ready to run. Put your songs into the `music` folder beside `ports`, or choose another folder in Settings.

Source (MIT): https://github.com/orcinus313/MX5K-Music-Player (folder `mx5kplayer`)

**About AI:** the code and the launch script were written with an AI assistant (Claude Code). I decided what it does and tested it on my devices.

**Tested so far** (not every device with the latest build)

- TrimUI Brick: muOS (MustardOS) and Knulli, 1024x768
- MANGMI AIR X: ROCKNIX (Adreno), 1920x1080
- Powkiddy X55: ROCKNIX (Libmali and Panfrost), 1280x720
- GKD Pixel2: plumOS and ZyperOS, 640x480

**I have no device for AmberELEC and dArkOS, and would be glad about testers**, also for 720x720 screens.

What to look at:
1. It starts, finds the songs and plays them without crackling
2. The buttons do what the line at the bottom of the screen says
3. Pulling out the headphones pauses the music; Start goes on
4. After sleep and wake the sound is right again
5. Select + Start quits and brings back the menu

If something is wrong, please send `ports/mx5kplayer/log.txt` before you start the player again, and the name of your device and system.

Download: https://github.com/orcinus313/MX5K-Music-Player/releases/download/mx5kplayer-test1/mx5kplayer.zip
Put the ZIP into the `autoinstall` folder of PortMaster without unpacking it, then start PortMaster.
