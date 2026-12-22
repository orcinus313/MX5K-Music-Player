# MX5K Music Player (PortMaster edition)

[日本語](README.md) | English

A local music player for the GKD 350H Ultra (1600×1440). The screens are in Japanese and English (switch with "言語 / Language" in Settings). It runs on ROCKNIX-based systems and on plumOS and ZyperOS (GKD Pixel2) and KNULLI (TrimUI Brick), and uses the network only while "Receive Songs over Wi-Fi" is open in Settings. On small screens such as 640×480 it switches by itself to a layout with larger text, and on wide screens such as 1920×1080 to one that fills the screen.

## Installing

Put the ZIP, without unpacking it, in `roms/ports/autoinstall` and start PortMaster. To install by hand, put `MX5K Music Player.sh` and the `mx5kmusic` folder in `roms/ports`.

If you used the earlier version, called GKD Music Player, install the new one and start it. The first start copies the library, queue, playlists, favorites and settings from `gkdmusic/conf` to `mx5kmusic/conf`. Once you have checked that it works, delete `GKD Music Player.sh` and the `gkdmusic` folder from `roms/ports`.

Put your music in `roms/music`. To use another folder, copy `mx5kmusic/config.example.ini` to `mx5kmusic/conf/config.ini` and set `MUSIC_DIR` to its absolute path. The player only reads your music files and never changes them, unless you delete one by holding X. On a device with Wi-Fi you can also send songs from the browser of a computer or phone (see "Sending songs over Wi-Fi" below).

On plumOS and ZyperOS (GKD Pixel2), the music folder is `Music` at the top of the card. If `Music` holds no songs and `roms/music` (`Roms/music` on ZyperOS) does, that folder is used instead. If both hold songs, only `Music` is used. To install by hand, use `roms/ports` (`Roms/Ports` on ZyperOS).

On MustardOS (muOS), the music folder is `music` at the top of the card. If it holds no songs and `ROMS/music` does, that folder is used instead.

The music folder can also be chosen on the device, with "Music Folder" (音楽フォルダ) in Settings. Open a place such as the card, go into the folder you want and choose "Use This Folder": the player starts again and reads the songs of that folder. The back button goes up one folder. "Automatic" goes back to the folder found as described above. A folder chosen here comes before `MUSIC_DIR` in `config.ini`. Favorites and playlists remember songs by their place in the music folder, so after a change of the folder some of their songs may not be found.

Formats: FLAC, MP3, AAC/M4A, ALAC, Ogg Vorbis, Opus, WAV, AIFF.

## Sending songs over Wi-Fi

1. Connect the device to the same Wi-Fi as your computer or phone, in the settings of its system.
2. Choose "Receive Songs over Wi-Fi" (Wi-Fiで曲を転送) in Settings. An address and a 4-digit number appear.
3. Open the address (it looks like `http://192.168.1.23:8080`) in the browser of the computer or phone, and enter the number.
4. Choose music files, or on a computer drop whole folders. When they have arrived, the songs join the library by themselves.

Folders keep their structure inside the music folder. Files without a folder go into the folder `Transfer`. You can send songs in the formats above, and JPEG and PNG pictures. A file whose name is already there is skipped, never replaced. Characters that a card cannot store (`: ? * " < > | \`) become `_`.

This works only while the transfer screen is open; the Back button ends it. If you close it while a file is arriving, nothing of that file is kept. The connection is not encrypted, so use it on a Wi-Fi that you trust, such as your own at home. After 10 wrong numbers it stops; open the screen again. The transfer goes on while the screen is dark, but breaks off when the device sleeps. It is handy for a few albums. For many songs, it is faster to put the card into your computer.

## Controls

Buttons are named as printed on the device.

| Button | Action |
|---|---|
| D-pad | Select. In lists, hold up or down to keep moving. On Now Playing, up and down move between the position bar and the row of buttons, and left and right choose a button (on the position bar they move 5 seconds, and go on while held; confirm to jump there) |
| B / A | Confirm / Back (A / B on plumOS for the GKD Pixel2, on KNULLI for the TrimUI Brick, and on ROCKNIX for the MANGMI AIR X; follow the hints at the bottom of the screen) |
| L / R | Switch screens |
| L2 | Previous song within the first 3 seconds of a song, otherwise back to the start of the song (works on every screen) |
| R2 | Next song (works on every screen) |
| Hold Back (about 0.5 s) | Go to Now Playing from any screen. A short press acts when you let go |
| START | Play / pause |
| X | Open the information about the chosen song (on Now Playing, the playing song). Press again to close it |
| Hold X (3 s) | Delete the file of the chosen song. It is deleted only when you choose "Delete the File" in the question that follows |
| Y | Menu (in Library and Queue) |
| Up or down while holding Y, in the queue or inside a playlist | Move the chosen song. The new order is saved when you let go of Y |
| Hold Y on Now Playing (about 0.5 s) | Add the playing song to the favorites, or remove it |
| Hold SELECT (about 1 s) | Turn off only the screen; the music goes on |
| SELECT + START | Quit (hold SELECT and press START) |

Confirm on a song in Library plays it and goes to Now Playing. Press R to return to the list. To play a song and stay in the list, press Y and choose "Play".

To change the order of the queue or of a playlist, hold Y and press up or down. Keep up or down pressed to move further. Sorting a playlist does not change songs that are already in the queue. While shuffle is on, moving songs in the queue does not change the order in which they are played.

"Track 3 / 12" on Now Playing means the third of the 12 songs in the queue. It is not shown for a song chosen under "All Songs".

The song information lies over the current screen. Left and right change the page, up and down scroll, and Back or X closes it.

1. File name, file path, file size, length
2. Title, artist, album, album artist, genre, year, track number, disc number, file format, bit rate, sample rate, ReplayGain
3. The albums of the song's artist. Confirm opens the album in Library with all its songs, including those by other artists

The "25" in the track number "3/25" is shown only when the tags of the file have the total. The bit rate is the average worked out from the size and length of the file, without the cover picture for FLAC, MP3, M4A, WAV and AIFF.

A file deleted by holding X cannot be brought back. "Cancel" is chosen first in the question. When you delete the playing song, the next one starts. Playlists keep the name of a deleted song, but skip it when they are played.

A heart marks the favorites: in the time row of Now Playing, and at the right of the songs in lists and the queue.

A and B, and X and Y with them, can be swapped with "Swap A/B and X/Y Buttons" (A/B・X/Yボタンの入れ替え) in Settings. Confirm and Back, and Menu and song information, change places at once, and the hints at the bottom of the screen follow it. Holding the Back button after the swap goes to Now Playing. Whatever the table above does with Y, such as marking favorites and moving songs, is done with X after the swap. The song information, and deleting a file by holding the button, are then on Y.

When no button is pressed for a while, the screen turns off by itself. Each press of confirm on "Power" (電源管理) in Settings changes the time: 30 s, 1 min, 3 min, 5 min, never. The default is 1 minute.

While the screen is off, any button in the table above turns it back on. That press only wakes the screen and does nothing else. The volume buttons work with the screen off. If the device cannot switch its backlight, this feature is not shown.

When you choose a song in an album, the player plays from that song to the end of the album and stops. Press START after it stops to play again from the first track. With repeat on, it goes back to the first track without stopping. The queue is replaced by all the songs of that album. Songs chosen under "Folders" and "Genres" behave the same way. A song chosen under "Search" or "Favorites" replaces the queue and is played on its own. A song chosen under "All Songs" is added to the end of the queue and played, unless it is already there; after it, the queue goes on.

Under "All Songs" or "Favorites", press Y on a song and choose "Shuffle All Songs" or "Shuffle Favorites": every song of the list replaces the queue, shuffle is turned on, and playback starts with the chosen song. Shuffle stays on, so turn it off on Now Playing before you listen to an album in its order.

Each press of confirm on the repeat button of Now Playing changes it: off, on (the whole queue), one (only the playing song). The icon shows a 1 for one song. L2 and R2 still go to the songs before and after it, and that song is then the one repeated.

To keep the queue and add a song to it, press Y and choose "Add to End of Queue" or "Play Next".

Songs in a folder are sorted by track number. A folder with songs that have no number, or share a number, is sorted by file name. Songs in a genre are grouped by album.

In the "Artists" list, press Y and choose "Play All Songs of This Artist" to put all of that artist's songs in the queue and play them from the start, in album order. Songs by other artists on the same albums are left out.

"Search" shows an on-screen keyboard. Type and press START (or "OK") to search. It looks in song titles, artist names, album names, folder names and file names (without the extension). Upper and lower case, hiragana and katakana, and full-width and half-width characters count as the same. Words separated by spaces must all be found in a song. Kanji cannot be typed, so search for kana or letters that appear in the names, not for their readings. On the results, press Y and choose "Play the Album with This Song" to play that album from its first track, or to change the search.

You can also quit with "Quit" (アプリを終了) in Settings. Quitting stops the music. The next start restores the last queue, paused, with the play button selected. Use the device's volume buttons for the volume. The power button puts the device to sleep and stops the music.

When headphones or a USB DAC are unplugged, the music pauses. It does not start again by itself when you plug them back in; press START.

On plumOS, the device's volume buttons set the player's own volume in 30 steps (1.8 dB each, down to about -60 dB). That is finer than the device's own 20 steps and goes much quieter. The top step is 0 dB, where the sound is passed on unchanged. At every step the device's own volume is kept at full, so that it does not touch the sound. The device's volume indicator may move for a moment when you press a volume button; it goes straight back. Now Playing shows the current volume, such as "-7.2 dB".

Press confirm on "Volume" (音量設定) in Settings to switch between "Software volume" and "System volume". When you switch from System volume back to Software volume, the sound is muted for about a second so that nothing plays loud. With System volume the player leaves the sound alone, and the volume buttons change the device's own volume in 20 steps. Use it to compare the two, or if you prefer the device's volume.

The speaker and headphones each keep their own volume, with either method. Set each with the volume buttons while it is in use, and the volume follows when you plug or unplug headphones. When you quit, the device's volume goes back to what it was before the player started.

On ZyperOS (GKD Pixel2), songs are played at their own sample rate (8, 16, 32, 44.1, 48 or 96 kHz; others are converted to a near one). The player uses the sound chip directly, so ZyperOS's equalizer and volume boost have no effect, and other programs (such as the sounds of the MENU button's menu) are silent while the player is open. To use them, put `SOUND_DEVICE=default` in `mx5kmusic/conf/config.ini`; the sound then goes through ZyperOS's 48 kHz mixer.

On ZyperOS (GKD Pixel2), the built-in speaker gets the sound 6 dB lower. The sound chip overflows when it adds up left and right for the speaker, which distorts loud songs even at a low volume. Turn the volume up if it is too quiet. The sound for headphones is not changed.

On ROCKNIX, the player uses the device's own volume, which is kept separately for the speaker and headphones. While the player is open, the volume buttons go on from the volume of the output in use, also right after you plug or unplug headphones. On the MANGMI AIR X, the system's sound driver fixes the output at 48 kHz and 16 bits, so every song is converted to 48 kHz.

On KNULLI (TrimUI Brick), songs are played at their own sample rate (8, 11.025, 12, 16, 22.05, 24, 32, 44.1, 48, 96 or 192 kHz; 88.2 and 176.4 kHz are converted to 44.1 kHz). The player uses the sound chip directly, and the volume buttons set the chip's volume in 30 steps (1.2 to 2.3 dB each, down to about -50 dB). The speaker and headphones each keep their own volume. KNULLI's own volume (in percent) is not used, and goes back to what it was when you quit. If KNULLI shows its volume when you press a volume button, that is not the player's volume; Now Playing shows the player's, such as "-22.0 dB".

KNULLI lowers the output by 18 dB when headphones are plugged in. If full volume is too quiet, open "Maximum Volume" (最大音量設定) in Settings and choose standard, +6 dB, +12 dB or +18 dB. It changes when you press confirm; Back leaves it as it was. **The sound gets louder as soon as you confirm**, so turn the volume down first and go up one step at a time. Background hiss may get louder too. The speaker is not affected. Quitting sets the standard level again, and the next start uses the limit you chose.

Other programs are silent while the player is open. To listen with Bluetooth headphones, connect them before you start the player; the sound then goes through KNULLI's 48 kHz mixer, with KNULLI's volume. To use the mixer always, put `SOUND_DEVICE=default` in `mx5kmusic/conf/config.ini`.

On MustardOS (muOS) on the TrimUI Brick, the player uses the sound chip directly in the same way, with the same volume handling as on KNULLI, because through MustardOS's sound server (PipeWire) the sound can stop in the middle of a song. The starting volume follows MustardOS's volume, which the player leaves unchanged. Where the chip cannot be opened, and with Bluetooth, the sound goes through the sound server as before. Right after waking from sleep, MustardOS may use the chip for a while, and playback pauses meanwhile; the player resumes by itself once the chip is free (up to about ten seconds). If it has not resumed after a minute, press play. While charging, MustardOS does not put the device to sleep, so the music goes on when the power button turns the screen off. While headphones are in, the player keeps the speaker off; after it leaves, the speaker is MustardOS's again, which may play its menu sounds on the speaker even with headphones in.

KNULLI's power saving (dimming, muting and sleeping after a time without buttons) waits while music plays. The screen turns off after the time chosen under "Power". While paused or stopped, KNULLI's settings apply. The device may not go to sleep by itself after the music has ended, so press the power button when you are done.

## Language

Each press of confirm on "言語 / Language" in Settings switches between Japanese and English. Song, album and artist names are not translated.

To switch to English the first time, press R three times to open Settings, go down to "言語 / Language" and press the confirm button.

## USB DAC (plumOS on the GKD Pixel2)

plumOS 0.1.5 cannot use USB DACs (the device has no USB audio driver). On a plumOS that supports them, these steps should work.

The USB port is normally set for charging, so a DAC is not seen just by plugging it in.

1. Unplug the charging cable and plug in the USB DAC.
2. In Settings, choose "Audio Output" (音声出力) and press confirm.
3. When "Connected to the USB DAC" (USB DACに接続しました) appears, the sound moves to the DAC.

Unplugging the DAC or quitting the player sets the port back to charging. If the player says it found nothing, the `USB DAC:` line in `mx5kmusic/log.txt` lists the devices that were seen.

## Settings and log

`mx5kmusic/conf/` holds the library index, queue, playlists, favorites, the language, button and screen-off settings, the volume of each output, and small copies of the album art. If something does not work, look at `mx5kmusic/log.txt`. The log of the start before is kept in `log-old.txt`.

On KNULLI the player writes the temperature, processor speed, charging state and the like to `mx5kmusic/health.txt` every 30 seconds, to find out why a device froze (`health-old.txt` is from the start before).

## Use of AI

This player is developed with AI assistants (such as Claude Code). The program, the launch script, the patches to MPD, the automatic tests and the manuals were written by AI as directed by the author. The author decides what is built and tests it on real devices. It has been tested on the devices in the table on the [project page](https://github.com/orcinus313/MX5K-Music-Player/blob/main/README.en.md) and on no others.

## Included software

MX5K Music Player itself is under the MIT License.

Music Player Daemon (GPL-2.0-or-later, with changes for this player), FFmpeg (LGPL-2.1-or-later), FLAC, libogg, libvorbis, libmpdclient (BSD), fmt (MIT), Noto Sans CJK JP (OFL-1.1). The licence texts are in `mx5kmusic/licenses/`.
