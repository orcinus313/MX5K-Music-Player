## Notes

MX5K Player plays the music files on your device: FLAC, MP3, AAC/M4A, ALAC, Ogg Vorbis, Opus, WAV, AIFF and APE.

- **Songs.** Put them into the `music` folder beside your `ports` folder. The player looks there and in the `music` folder of each card, and uses the first one that has songs. `Settings > Music Folder` chooses any other folder.
- **Wi-Fi.** `Settings > Receive Songs over Wi-Fi` shows an address and a number. Open the address in a browser on the same network, enter the number and choose songs. The player listens on the network only while this page is open. To use another Wi-Fi, quit the player, choose the network in the settings of your device, then start the player and open this page again.
- **Language.** English at first. `Settings > 言語 / Language` switches between English and Japanese.
- **Theme.** `Settings > Theme` changes the colors: Standard, Black and Red, Sakura, Blue.
- **Volume.** Use the volume buttons of your device. Now Playing shows its volume where the system tells it. `Player Volume` in Settings lowers the sound further, down to -45 dB in steps of 1 dB. Speaker and headphones each keep their own value: plug in the headphones first to set theirs, for example when even the lowest volume of the device is too loud for them. plumOS makes all sound up to 15 dB louder, which cuts off the peaks of loud songs; the player takes that back by itself.
- **Loud songs crackle on the speaker?** The sound chip of the GKD Pixel2 can overflow when it mixes left and right for its speaker, even at a low volume. Lower `Player Volume` until it is gone, about -6 dB, and turn the device up instead. Headphones do not need that.
- **ReplayGain.** Off at first. `ReplayGain` in Settings turns it on for files that have the tags. The player never writes to your songs.
- **Headphones.** Where the system reports it, pulling out the headphones pauses the music. **Pause before you plug headphones in while the speaker is loud:** on some systems the first moment comes out of them at the volume of the speaker, before the system changes to theirs. In the same way, the speaker may be heard for a moment when they are pulled out.
- **Sleep.** The screen goes dark after a minute and the music goes on. Any button lights it again. `Screen Off` in Settings sets the time.
- **The sound stops after some minutes?** Some systems mute the sound or go to sleep when no button was pressed for a while. On MustardOS and KNULLI the player holds back that idle timer (dimming, muting, sleep) for as long as music plays. On other systems, look for it in the power settings and turn it off.
- **Question marks in the names of files?** Some systems, such as ROCKNIX, read cards with FAT32 without letters beyond English, and hand every other letter to the player as `?`. Use a card with exFAT for such names.
- Cue sheets are not supported.

MX5K Player was written by orcinus313 with the help of an AI assistant (Claude Code). Thanks to the FFmpeg and SDL projects, and to the Noto CJK project for the font.

## Controls

The letters are those printed on the device, as far as the system knows them. A and B, X and Y can change places in Settings.

| Button | Action |
|--|--|
| D-pad | Choose; hold to go on |
| A | Confirm |
| B | Back; hold for Now Playing |
| X | About the song; hold for 3 seconds to delete its file, after a question |
| Y | Menu for the song, the queue or the playlist |
| Y (hold) on Now Playing | Add to or remove from favorites |
| Y + up / down | Move the song in the queue or the playlist |
| L1 / R1 | Change the page, also in the information about a song |
| L2 / R2 | Previous / next song |
| Start | Play / pause |
| Select (hold) | Screen off and buttons locked; Select or Start lights it again. L2, R2 and the volume buttons work in the dark |
| Select + R1 | Save a screenshot as `screenshot-….png` in the folder of the port, `ports/mx5kplayer` |
| Select + Start | Quit |

## Compile

The source is in the folder `mx5kplayer` of https://github.com/orcinus313/MX5K-Music-Player. Docker and `ffmpeg-9.0.tar.xz` from https://ffmpeg.org/releases/ are needed.

```shell
git clone https://github.com/orcinus313/MX5K-Music-Player
cd MX5K-Music-Player/mx5kplayer
mkdir sources
curl -o sources/ffmpeg-9.0.tar.xz https://ffmpeg.org/releases/ffmpeg-9.0.tar.xz
./build.sh sources build
```

The player is `build/stage/mx5kplayer.aarch64`. FFmpeg is linked into it with only the parts for audio files; `container-build.sh` has the options.
