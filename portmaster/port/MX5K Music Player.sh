#!/bin/bash

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

source "$controlfolder/control.txt"
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"
# get_controls is not called: the player reads the gamepad through SDL itself, and
# a remapped A/B would no longer match the button names that it shows on screen.

GAMEDIR="/$directory/ports/mx5kmusic"
CONFDIR="$GAMEDIR/conf"
PIDFILE="/tmp/mx5kmusic-mpd.pid"

cd "$GAMEDIR" || exit 1
# What was written before a device froze must outlive the next start.
[ -s "$GAMEDIR/log.txt" ] && mv -f "$GAMEDIR/log.txt" "$GAMEDIR/log-old.txt"
exec > "$GAMEDIR/log.txt" 2>&1
### Before it was called MX5K Music Player, the port lived in gkdmusic. Its library,
### settings and playlists are copied once; the old folder is left for the user.
OLDCONF="/$directory/ports/gkdmusic/conf"
if [ ! -e "$CONFDIR" ] && [ -d "$OLDCONF" ]; then
  echo "Copying the settings of $OLDCONF"
  cp -a "$OLDCONF" "$CONFDIR.copying" && mv "$CONFDIR.copying" "$CONFDIR" || rm -rf "$CONFDIR.copying"
fi
mkdir -p "$CONFDIR/playlists"
echo "System: ${CFW_NAME:-unknown} ${CFW_VERSION:-}"
chmod +x "$GAMEDIR/bin/mpd" "$GAMEDIR/bin/gkd-dap-ui" 2>/dev/null

### Music folder: conf/config.ini may name another one. plumOS and ZyperOS keep music in
### a folder at the top of the card; the one beside the ports is used where only it has songs.
# The firmware or a computer may have put empty folders and other files there.
has_songs() {
  [ -n "$(find "$1/" -type f ! -name '._*' \( -iname '*.flac' -o -iname '*.mp3' -o -iname '*.m4a' \
    -o -iname '*.aac' -o -iname '*.ogg' -o -iname '*.opus' -o -iname '*.wav' -o -iname '*.aif' \
    -o -iname '*.aiff' \) 2>/dev/null | head -n 1)" ]
}
MUSIC_DIR="/$directory/music"
CARD=""
case "$CFW_NAME" in
  plumOS) CARD="${PLUMOS_SDCARD_ROOT:-/mnt/plumos-user}" ;;
  ZyperOS) CARD="${GKDMUSIC_CARD:-/mnt/SDCARD}" ;;
esac
if [ -n "$CARD" ]; then
  # plumOS gives ports a directory that holds nothing but them.
  roms=$(dirname "$(readlink -f "/$directory/ports")")
  MUSIC_DIR="$CARD/Music"
  if ! has_songs "$MUSIC_DIR" && has_songs "$roms/music"; then
    MUSIC_DIR="$roms/music"
  fi
fi
### MustardOS (muOS) gives the top of the card, where the folders of the system are in ROMS.
if [ "$CFW_NAME" = "muOS" ] && ! has_songs "$MUSIC_DIR" && has_songs "/$directory/ROMS/music"; then
  MUSIC_DIR="/$directory/ROMS/music"
fi
# The value of a line "name = value", without the marks that Windows editors leave.
setting() {
  local value
  [ -f "$CONFDIR/config.ini" ] || return 0
  value=$(sed -n "s/^[[:space:]]*$1[[:space:]]*=[[:space:]]*//p" "$CONFDIR/config.ini" | tr -d '\r' | tail -n 1)
  value="${value%"${value##*[![:space:]]}"}"
  case "$value" in
    *[\"\\]*) echo "$1 contains a quote or backslash and was ignored: $value" >&2 ;;
    *) echo "$value" ;;
  esac
}
custom=$(setting MUSIC_DIR)
case "$custom" in
  "") ;;
  /*) MUSIC_DIR="$custom" ;;
  *) echo "MUSIC_DIR must be an absolute path and was ignored: $custom" ;;
esac
### A folder chosen in Settings comes before all of these.
AUTO_DIR="$MUSIC_DIR"
chosen=$(head -n 1 "$CONFDIR/music-folder" 2>/dev/null)
case "$chosen" in
  *[\"\\]*) echo "The chosen music folder contains a quote or backslash and was ignored: $chosen" ;;
  /*) MUSIC_DIR="$chosen"; echo "Music folder chosen in Settings" ;;
esac
### The places where Settings lets the user look for a music folder, each once.
FOLDERS=(--folder-store "$CONFDIR/music-folder" --auto-folder "$AUTO_DIR")
roots=""
for place in "/$directory" "$(dirname "$(readlink -f "/$directory/ports")")" "$CARD" /mnt/mmc /mnt/sdcard /mnt/SDCARD \
    /storage/roms /userdata/roms /roms /roms2 /media/* /run/media/*/*; do
  [ -n "$place" ] && [ -d "$place" ] || continue
  place=$(readlink -f "$place")
  case ",$roots," in *",$place,"*) continue ;; esac
  roots="$roots${roots:+,}$place"
  FOLDERS+=(--folder-root "$place")
done
echo "Music folder choices: $roots"
# A missing folder (card not inserted) must not empty the saved library.
AUTO_UPDATE="no"
UPDATE=()
if [ -d "$MUSIC_DIR" ]; then
  AUTO_UPDATE="yes"
  UPDATE=(--update-library)
else
  echo "Music folder not found: $MUSIC_DIR"
fi
echo "Music folder: $MUSIC_DIR"

### Session of the handheld. Values already set by the firmware are kept.
export XDG_RUNTIME_DIR="${XDG_RUNTIME_DIR:-/var/run/0-runtime-dir}"
if [ -z "$SDL_VIDEODRIVER" ] && [ -S "$XDG_RUNTIME_DIR/${WAYLAND_DISPLAY:-wayland-1}" ]; then
  export WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-1}" SDL_VIDEODRIVER=wayland
fi
PULSE="$XDG_RUNTIME_DIR/pulse/native"
# Library paths of a firmware can break the port, but on plumOS they lead to SDL2.
RUN=(env -u LD_LIBRARY_PATH)
[ "$CFW_NAME" = "plumOS" ] && RUN=()

### The hardware itself, where the port has to know it.
hardware() {
  cat "${GKDMUSIC_COMPATIBLE:-/proc/device-tree/compatible}" 2>/dev/null | tr '\0' '\n' | grep -qE "$1"
}
ZYPEROS_PIXEL2=""
[ "$CFW_NAME" = "ZyperOS" ] && hardware '^gamekiddy,gkd-pixel2$' && ZYPEROS_PIXEL2=1

### KNULLI on the TrimUI Brick and its relatives. The sound server converts every song to 48 kHz
### and 16 bits, and its volume is nearly silent below 20%. Alone on the chip (Allwinner A133),
### each song keeps its own sample rate, and the player turns the digital volume of the chip.
KNULLI=""
case "$CFW_NAME" in [Kk][Nn][Uu][Ll][Ll][Ii]) KNULLI=1 ;; esac
KROOT="$GKDMUSIC_KNULLI_ROOT"
CHIP=""
CHIP_CONTROL="name='digital volume'"
CHIP_FULL=""
# The value at which the system leaves the control. It outlives a launcher that was killed.
CHIP_KEPT=/tmp/mx5kmusic-chip-volume
SYSTEM_VOLUME=""
knulli_chip() {
  local sink
  case "$(cat "$KROOT/boot/boot/knulli.board" 2>/dev/null)" in trimui-*) ;; *) return 1 ;; esac
  [ -z "$(setting SOUND_DEVICE)" ] || { echo "Sound chip: not used, SOUND_DEVICE is set"; return 1; }
  sink=$(LANG=C timeout 5 pactl get-default-sink 2>/dev/null)
  # Bluetooth and other outputs stay with the sound server.
  case "$sink" in *sndcodec*) ;; *) echo "Sound chip: not used, the output is ${sink:-unknown}"; return 1 ;; esac
  chip_volume || return 1
  # The server lets go of the chip, and takes it again by itself when something plays.
  timeout 5 pactl suspend-sink "$sink" 1
  open_chip 5
}
### MustardOS (muOS) on the same handhelds: its sound server (PipeWire) can stop in the middle of a
### song while it keeps the chip, and lets go of the chip after some seconds of silence.
muos_chip() {
  local sink
  amixer -c 0 cget "$CHIP_CONTROL" >/dev/null 2>&1 || return 1
  echo "Sound server: XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-none} PIPEWIRE_RUNTIME_DIR=${PIPEWIRE_RUNTIME_DIR:-none}" \
    "tools: $(for tool in pactl wpctl pw-cli; do command -v "$tool" >/dev/null && printf '%s ' "$tool"; done)"
  [ -z "$(setting SOUND_DEVICE)" ] || { echo "Sound chip: not used, SOUND_DEVICE is set"; return 1; }
  if command -v pactl >/dev/null; then
    sink=$(LANG=C timeout 5 pactl get-default-sink 2>/dev/null)
    case "$sink" in *bluez*) echo "Sound chip: not used, the output is $sink"; return 1 ;; esac
    echo "Sound server output: ${sink:-unknown}"
    [ -n "$sink" ] && timeout 5 pactl suspend-sink "$sink" 1
  fi
  chip_volume || return 1
  # On MustardOS 2606 the chip was free after about ten seconds.
  open_chip 60
}
# The value of the chip's volume that the system leaves.
chip_volume() {
  CHIP_VALUE=$(cat "$CHIP_KEPT" 2>/dev/null)
  [ -n "$CHIP_VALUE" ] || CHIP_VALUE=$(amixer -c 0 cget "$CHIP_CONTROL" 2>/dev/null | sed -n 's/^ *: values=\([0-9][0-9]*\).*/\1/p')
  [ -n "$CHIP_VALUE" ] || { echo "Sound chip: no volume control"; return 1; }
}
# Tries to open the chip, as many times as asked.
try_chip() {
  head -c 17640 /dev/zero | timeout 5 aplay -q -t raw -D "${GKDMUSIC_CHIP:-hw:0,0}" -f S16_LE -r 44100 -c 2 -
}
open_chip() {
  local try
  for try in $(seq "$1"); do
    # The first error is enough in the log.
    if { [ "$try" = 1 ] && try_chip; } || { [ "$try" != 1 ] && try_chip 2>/dev/null; }; then
      echo "$CHIP_VALUE" > "$CHIP_KEPT"
      CHIP_FULL="$CHIP_VALUE"
      [ "$try" -gt 1 ] && echo "Sound chip: opened at try $try"
      return 0
    fi
    sleep 0.3
  done
  echo "Sound chip: it cannot be opened after $1 tries"
  return 1
}
if [ -n "$KNULLI" ] && knulli_chip; then
  CHIP="${GKDMUSIC_CHIP:-hw:0,0}"
  SYSTEM_VOLUME=$(timeout 5 knulli-audio getSystemVolume)
  case "$SYSTEM_VOLUME" in
    ""|*[!0-9]*)
      # On the TrimUI Brick it may say nothing.
      SYSTEM_VOLUME=$(LANG=C timeout 5 pactl get-sink-volume @DEFAULT_SINK@ | sed -n 's/^[^%]*[^0-9%]\([0-9][0-9]*\)%.*/\1/p' | head -n 1)
      ;;
  esac
elif [ "$CFW_NAME" = "muOS" ] && muos_chip; then
  CHIP="${GKDMUSIC_CHIP:-hw:0,0}"
  SYSTEM_VOLUME=$(LANG=C timeout 5 wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null | awk '$1 == "Volume:" { printf "%d", $2 * 100 + 0.5 }')
fi

### Sound server where there is one, otherwise ALSA with the firmware's device.
if [ -n "$CHIP" ]; then
  # The driver takes any rate without an error, but has a clock only for these.
  OUTPUT="type \"alsa\"
  device \"$CHIP\"
  upper_24bit \"yes\"
  allowed_formats \"48000:*:2 44100:*:2 96000:*:2 192000:*:2 32000:*:2 24000:*:2 22050:*:2 16000:*:2 12000:*:2 11025:*:2 8000:*:2\"
  close_on_pause \"no\"
  always_on \"yes\""
  # Through MustardOS's sound server the music stops, so there the player waits for the chip.
  [ -n "$KNULLI" ] && OUTPUT="$OUTPUT
  fallback_device \"default\""
  # MPD pauses when the chip fails, for example when the system holds it after a sleep.
  export GKDMUSIC_RESUME_AFTER_ERROR=1
  # MustardOS turns the speaker off only when headphones go in, not for those already in.
  if [ -z "$KNULLI" ]; then
    # Either of these turns the speaker on when the sound starts.
    export GKDMUSIC_SPEAKER_SWITCH="HpSpeaker Switch,LINEOUT Switch"
    # Where the driver leaves the line of the amplifier to MustardOS, its S80 script turns it on after
    # each sleep, whatever is in the socket. The number is from there.
    muos="$GKDMUSIC_MUOS_ROOT/opt/muos/device/config"
    line=$(cat "$muos/audio/speaker_gpio" 2>/dev/null)
    case "$line$(cat "$muos/board/name" 2>/dev/null)" in tui-*) line=230 ;; esac
    if [ -n "$line" ] && [ -w "$GKDMUSIC_MUOS_ROOT/sys/class/gpio/gpio$line/value" ]; then
      export GKDMUSIC_SPEAKER_LINE="$GKDMUSIC_MUOS_ROOT/sys/class/gpio/gpio$line/value"
      echo "Speaker amplifier: line $line is $(cat "$GKDMUSIC_SPEAKER_LINE")"
    else
      echo "Speaker amplifier: no line (${line:-none}, $(cat "$muos/board/name" 2>/dev/null))"
    fi
    # After a sleep the chip's clock is wrong until a rate of the other family was chosen.
    OUTPUT="$OUTPUT
  switch_clock \"yes\""
  fi
  SOUND=(--alsa --chip-volume "0:digital volume:$CHIP_FULL" --chip-store "$CONFDIR/chip-volumes"
    --headphone-gain "Headphone Volume:3"  # As in KNULLI's trimui-volume-attenuate.
    --start-volume "${SYSTEM_VOLUME:-50}")
  echo "Sound: ALSA $CHIP, full volume at $CHIP_FULL, system volume ${SYSTEM_VOLUME:-unknown}"
elif [ "$CFW_NAME" = "ROCKNIX" ] || [ -S "$PULSE" ]; then
  OUTPUT="type \"pulse\"
  server \"unix:$PULSE\""
  SOUND=(--pulse-socket "$PULSE")
  echo "Sound: PulseAudio"
else
  # Opening the device clicks, so it stays open while paused or stopped.
  DEVICE="${AUDIODEV:-default}"
  # The default device of ZyperOS mixes all programs at 48 kHz. Alone on the chip, each song
  # keeps its own sample rate; where that cannot be opened, the default device is used.
  [ -n "$ZYPEROS_PIXEL2" ] && [ -z "$AUDIODEV" ] && DEVICE="${GKDMUSIC_CHIP:-plughw:0,0}"
  custom=$(setting SOUND_DEVICE)
  [ -n "$custom" ] && DEVICE="$custom"
  OUTPUT="type \"alsa\"
  device \"$DEVICE\"
  close_on_pause \"no\"
  always_on \"yes\""
  [ "$DEVICE" != "${AUDIODEV:-default}" ] && OUTPUT="$OUTPUT
  fallback_device \"${AUDIODEV:-default}\""
  SOUND=(--alsa)
  echo "Sound: ALSA $DEVICE"
fi
MIXER=none

### plumOS keeps the volume in a file, and its only USB port is turned round
### for a DAC when the user asks for that in Settings, never by itself.
### The player sets MPD's volume in finer steps and keeps the file near full,
### so the system's volume is given back when it leaves.
USB_DAC=""
VOLUME_FILE=""
VOLUME_BEFORE=""
if [ "$CFW_NAME" = "plumOS" ]; then
  VOLUME_FILE="${GKDMUSIC_VOLUME_FILE:-/run/plumos/volume/current}"
  VOLUME_BEFORE=$(head -n 1 "$VOLUME_FILE" 2>/dev/null)
  case "$VOLUME_BEFORE" in ""|*[!0-9]*) VOLUME_BEFORE="" ;; esac
  MIXER=software
  SOUND+=(--volume-file "$VOLUME_FILE" --volume-steps 20 --volume-store "$CONFDIR/volumes")
  if [ -x "${GKDMUSIC_USB_HOST:-/usr/lib/plumos/init.d/15-usb-host-reenumerate}" ]; then
    USB_DAC="$GAMEDIR/usb-dac.sh"
    SOUND+=(--usb-tool "$USB_DAC")
  fi
fi
# The sound chip of the GKD Pixel2 adds up left and right for its speaker before it applies the
# volume, so loud songs are distorted at any volume. 90 is -6 dB, half: that cannot overflow.
if [ -n "$ZYPEROS_PIXEL2" ] && [ "${SOUND[0]}" = --alsa ]; then
  MIXER=software
  SOUND+=(--speaker-level 90)
fi
# The GKD Pixel2 has the headphone contact on this pin, high when something is plugged in.
# The firmware's driver keeps it for itself, so the player reads its level at this address.
HEADPHONE_PIN="$GKDMUSIC_HEADPHONE_PIN"
[ "$CFW_NAME" = "plumOS" ] && hardware 'rk3326|px30' && HEADPHONE_PIN=gpio2:22@ff260050
# ZyperOS moves the sound to the speaker as soon as the driver reports the change, 150 ms after
# it happened. "=" has the player look at the pin alone, so that the music stops before that.
[ -n "$ZYPEROS_PIXEL2" ] && HEADPHONE_PIN="=gpio2:22@ff260050"
[ -n "$HEADPHONE_PIN" ] && SOUND+=(--headphone-pin "$HEADPHONE_PIN")
[ -n "$GKDMUSIC_SOUND_ROOT" ] && SOUND+=(--sound-root "$GKDMUSIC_SOUND_ROOT")

### Screen-off while playing is offered only where the backlight can be switched.
BACKLIGHT=""
for light in "${GKDMUSIC_BACKLIGHT_ROOT:-/sys/class/backlight}"/*; do
  if [ -w "$light/bl_power" ]; then
    BACKLIGHT="$light"
    break
  fi
done
# The TrimUI Brick has no such control; KNULLI's own program turns its screen off.
SCREEN_TOOL=""
if [ -z "$BACKLIGHT" ] && [ -n "$KNULLI" ] && tool=$(command -v knulli-brightness) && grep -q dispoff "$tool"; then
  SCREEN_TOOL="$tool"
fi
echo "Backlight: ${BACKLIGHT:-${SCREEN_TOOL:-none}}"

### KNULLI dims the screen and mutes the sound after some minutes without a button, and then
### sleeps. It waits for as long as this file is there, which is while music plays.
PLAYING_FILE=""
KNULLI_OPTIONS=()
if [ -n "$KNULLI" ]; then
  if [ -d "$KROOT/var/run/battery-saver" ]; then
    PLAYING_FILE="$KROOT/var/run/battery-saver/mx5kmusic.pause"
    KNULLI_OPTIONS+=(--playing-file "$PLAYING_FILE")
  fi
  # It names the buttons of a port by their place, unless it was told to use the Xbox layout.
  [ -e "$KROOT/var/run/ports_xbox_layout.flag" ] || KNULLI_OPTIONS+=(--printed-buttons)
fi

### ROCKNIX shows the gamepads of many handhelds as a DualSense (InputPlumber), whose buttons SDL
### names by their place: A is the lower one. The system's menu calls the right one A, as printed.
PADS=()
if [ "$CFW_NAME" = "ROCKNIX" ]; then
  menu="${GKDMUSIC_ES_INPUT:-/storage/.config/emulationstation/es_input.cfg}"
  ids=""
  for pad in 4c050000e60c=054c:0ce6 4c050000f20d=054c:0df2; do
    # Button 0 is the lower one. The user may have chosen it as A in the menu.
    button=$(sed -n "/deviceGUID=\"[0-9a-f]*${pad%=*}/,/<\/inputConfig>/s/.*name=\"a\".* id=\"\([0-9]*\)\".*/\1/p" "$menu" 2>/dev/null | tail -n 1)
    [ "$button" = 0 ] || ids="$ids${ids:+,}${pad#*=}"
  done
  [ -n "$ids" ] && PADS=(--printed-pads "$ids")
fi

### ROCKNIX remembers one volume, and its volume buttons count from there. The sound server has one
### for each output, so after a change of the output the first press would jump, perhaps to a very
### loud one. What really plays is written down then; the sound itself is not touched.
# Prints "<volume> <output and socket>".
output_volume() {
  local sink
  sink=$(LC_ALL=C timeout 5 pactl get-default-sink 2>/dev/null)
  [ -n "$sink" ] && LC_ALL=C timeout 5 pactl list sinks 2>/dev/null | awk -v sink="$sink" '
    $1 == "Name:" { mine = ($2 == sink) }
    mine && $1 == "Volume:" { for (i = 2; i <= NF; i++) if ($i ~ /^[0-9]+%$/) { volume = $i; break } }
    mine && $1 == "Active" && $2 == "Port:" { port = substr($0, index($0, ":") + 2) }
    END { if (volume != "") { sub(/%/, "", volume); print volume, sink, port } }'
}
follow_output() {
  local event volume output known="" until=0
  while read -r event; do
    case "$event" in *" on sink #"*|*" on server"*|*" on card #"*|start) ;; *) continue ;; esac
    kill -0 "$$" 2>/dev/null || return
    read -r volume output < <(output_volume)
    [ -n "$volume" ] || continue
    if [ "$output" != "$known" ]; then
      known="$output"
      until=$((SECONDS + 3))  # The server may set the volume of the new output a moment later.
    fi
    if [ "$SECONDS" -le "$until" ] && [ "$(get_setting audio.volume)" != "$volume" ]; then
      echo "Volume of $output: $volume%"
      set_setting audio.volume "$volume"
    fi
  done
}
events_pid=""
follow_pid=""

### A TrimUI Brick froze during long playback, with nothing in the log. Every 30 seconds its state is
### written to the card at once, so that the last lines tell what came before.
HEALTH=""
[ -n "$KNULLI" ] && HEALTH="$GAMEDIR/health.txt"
# Prints "<name>=<state>:<processor time>" of a process; the time stands still when it hangs.
process_state() {
  echo "$1=$(awk '{ print $3 ":" $14 + $15 }' "/proc/$2/stat" 2>/dev/null)"
}
health_line() {
  local zone supply part line
  line="$(date '+%F %T') up=$(cut -d' ' -f1 /proc/uptime) load=$(cut -d' ' -f1-3 /proc/loadavg | tr ' ' ,)"
  line="$line free=$(awk '/^MemAvailable/ { print int($2 / 1024) }' /proc/meminfo)MB"
  for zone in "$KROOT"/sys/class/thermal/thermal_zone*; do
    [ -r "$zone/temp" ] && line="$line $(cat "$zone/type" 2>/dev/null)=$(cat "$zone/temp" 2>/dev/null)"
  done
  line="$line cpu=$(cat "$KROOT/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq" 2>/dev/null)"
  for supply in "$KROOT"/sys/class/power_supply/*; do
    [ -d "$supply" ] || continue
    line="$line ${supply##*/}="
    for part in status online capacity voltage_now current_now temp; do
      [ -r "$supply/$part" ] && line="$line$part:$(cat "$supply/$part" 2>/dev/null | tr ' ' _),"
    done
  done
  line="$line $(process_state mpd "$mpd_pid") $(process_state ui "$ui_pid")"
  echo "$line sound=$(awk '/^(state|hw_ptr)/ { printf "%s:", $NF }' /proc/asound/card0/pcm0p/sub0/status 2>/dev/null)"
}
watch_health() {
  local nap="" last="" news file
  trap '[ -n "$nap" ] && kill "$nap" 2>/dev/null; exit 0' TERM
  # A kernel that crashed may have kept its last words.
  for file in "$KROOT"/sys/fs/pstore/*; do
    [ -f "$file" ] && { echo "== ${file##*/}"; tail -n 60 "$file"; } >> "$HEALTH"
  done
  while kill -0 "$$" 2>/dev/null; do
    health_line >> "$HEALTH"
    # New messages of the kernel, by their time.
    news=$(dmesg 2>/dev/null | awk -v last="${last:--1}" '
      match($0, /\[ *[0-9]+\.[0-9]+\]/) { at = substr($0, RSTART + 1, RLENGTH - 2); if (at + 0 > last + 0) print }' | tail -n 40)
    if [ -n "$news" ]; then
      echo "$news" >> "$HEALTH"
      last=$(echo "$news" | tail -n 1 | sed 's/^[^[]*\[ *\([0-9.]*\)\].*/\1/')
    fi
    sync "$HEALTH" "$GAMEDIR/log.txt" 2>/dev/null || sync
    sleep 30 &
    nap=$!
    wait "$nap"
  done
}
health_pid=""

mpd_pid=""
ui_pid=""
RUNDIR=""

# True while the process is this port's own MPD, so a reused PID is never signalled.
is_our_mpd() {
  [ -n "$1" ] && cat "/proc/$1/cmdline" 2>/dev/null | tr '\0' '\n' | grep -qF "$GAMEDIR/bin/mpd"
}

stop_mpd() {
  is_our_mpd "$1" || return 0
  kill -CONT "$1" 2>/dev/null
  kill -TERM "$1" 2>/dev/null
  for _ in $(seq 50); do
    is_our_mpd "$1" || return 0
    sleep 0.1
  done
  echo "MPD did not stop in time"
  kill -KILL "$1" 2>/dev/null
}

cleanup() {
  trap - EXIT
  trap '' HUP INT TERM
  if [ -n "$ui_pid" ] && kill -0 "$ui_pid" 2>/dev/null; then
    kill -TERM "$ui_pid" 2>/dev/null
    wait "$ui_pid"
  fi
  # The player lights the screen when it leaves, but not when it was killed or crashed.
  if [ -n "$BACKLIGHT" ] && [ "$(cat "$BACKLIGHT/bl_power")" = 4 ]; then
    echo "Turning the screen back on"
    echo 0 > "$BACKLIGHT/bl_power"
  fi
  # This file is there while the screen is off.
  if [ -n "$SCREEN_TOOL" ] && [ -e "$KROOT/var/run/knulli-brightness" ]; then
    echo "Turning the screen back on"
    "$SCREEN_TOOL" dispon
  fi
  [ -n "$PLAYING_FILE" ] && rm -f "$PLAYING_FILE"
  [ -n "$follow_pid" ] && kill "$events_pid" "$follow_pid" 2>/dev/null
  [ -n "$health_pid" ] && kill "$health_pid" 2>/dev/null
  stop_mpd "$mpd_pid"
  # Only now, when nothing plays that would suddenly be loud. The volume buttons have also
  # moved the system's volume.
  if [ -n "$CHIP" ]; then
    amixer -q -c 0 cset "$CHIP_CONTROL" "$CHIP_FULL" >/dev/null && rm -f "$CHIP_KEPT"
    # MustardOS has them on, and stores them when it shuts down: left off, the speaker would stay silent.
    if [ -n "$GKDMUSIC_SPEAKER_SWITCH" ]; then
      amixer -q -c 0 cset "name='LINEOUT Switch'" on >/dev/null
      amixer -q -c 0 cset "name='HpSpeaker Switch'" on >/dev/null
    fi
    [ -n "$KNULLI" ] && [ -n "$SYSTEM_VOLUME" ] && knulli-audio setSystemVolume "$SYSTEM_VOLUME" >/dev/null
  fi
  if [ -n "$VOLUME_BEFORE" ] && [ -w "$VOLUME_FILE" ]; then
    echo "$VOLUME_BEFORE" > "$VOLUME_FILE.mx5kmusic" && mv -f "$VOLUME_FILE.mx5kmusic" "$VOLUME_FILE"
    # The firmware may have stored the player's value for the next start.
    command -v plumos-volume-control >/dev/null && plumos-volume-control persist-runtime >/dev/null 2>&1
  fi
  [ -n "$USB_DAC" ] && [ -n "$RUNDIR" ] && sh "$USB_DAC" release
  rm -f "$PIDFILE"
  [ -n "$RUNDIR" ] && rm -rf "$RUNDIR"
  type pm_finish >/dev/null 2>&1 && pm_finish
}
trap cleanup EXIT
trap 'exit 143' HUP INT TERM

### A launcher that was killed outright may have left its MPD playing.
[ -f "$PIDFILE" ] && stop_mpd "$(cat "$PIDFILE")"

### The socket needs a Unix file system, which the card may not have.
RUNDIR=$(mktemp -d /tmp/mx5kmusic.XXXXXX) || exit 1
export GKDMUSIC_USB_STATE="$RUNDIR/usb-port"

cat > "$RUNDIR/mpd.conf" <<EOF
music_directory "$MUSIC_DIR"
playlist_directory "$CONFDIR/playlists"
db_file "$CONFDIR/database"
state_file "$CONFDIR/state"
bind_to_address "$RUNDIR/mpd.sock"
filesystem_charset "UTF-8"
restore_paused "yes"
auto_update "$AUTO_UPDATE"
max_playlist_length "100000"
max_output_buffer_size "65536"
replaygain "off"
audio_output {
  $OUTPUT
  name "MX5K Music Player"
  mixer_type "$MIXER"
}
EOF

"${RUN[@]}" "$GAMEDIR/bin/mpd" --no-daemon --stderr "$RUNDIR/mpd.conf" &
mpd_pid=$!
echo "$mpd_pid" > "$PIDFILE"
for _ in $(seq 100); do
  [ -S "$RUNDIR/mpd.sock" ] && break
  kill -0 "$mpd_pid" 2>/dev/null || { echo "MPD failed to start"; break; }
  sleep 0.1
done

# get_setting and set_setting come from the system's profile, which control.txt reads.
if [ "$CFW_NAME" = "ROCKNIX" ] && type get_setting set_setting pactl >/dev/null 2>&1 &&
    [ -n "$(get_setting audio.volume)" ]; then
  exec 3< <(echo start; LC_ALL=C exec pactl subscribe 2>/dev/null)
  events_pid=$!
  follow_output <&3 &
  follow_pid=$!
  exec 3<&-
fi

BATTERY=()
for supply in /sys/class/power_supply/*; do
  if [ "$(cat "$supply/type" 2>/dev/null)" = "Battery" ] && [ -r "$supply/capacity" ]; then
    BATTERY=(--battery "$supply/capacity")
    break
  fi
done

BLANK=()
[ -n "$BACKLIGHT" ] && BLANK=(--backlight "$BACKLIGHT")
[ -n "$SCREEN_TOOL" ] && BLANK=(--screen-tool "$SCREEN_TOOL")

### GKD firmware v37 turns the backlight off through this hook.
WAKE=()
if [ -f /storage/.config/emulationstation/scripts/90-gkd-idle-backlight.sh ]; then
  WAKE=(--v37-backlight-wake --idle-grace-ms 12000)
fi

"${RUN[@]}" "$GAMEDIR/bin/gkd-dap-ui" --fullscreen --software \
  --font "$GAMEDIR/assets/NotoSansCJKjp-Regular.otf" \
  --socket "$RUNDIR/mpd.sock" "${SOUND[@]}" --music-root "$MUSIC_DIR" \
  --settings "$CONFDIR/layout" --history "$CONFDIR/history" \
  --favorites "$CONFDIR/favorites" --playlist-dir "$CONFDIR/playlists" \
  --thumbnail-dir "$CONFDIR/thumbnails" \
  "${BATTERY[@]}" "${BLANK[@]}" "${KNULLI_OPTIONS[@]}" "${PADS[@]}" "${WAKE[@]}" "${UPDATE[@]}" "${FOLDERS[@]}" &
ui_pid=$!
if [ -n "$HEALTH" ]; then
  [ -s "$HEALTH" ] && mv -f "$HEALTH" "$GAMEDIR/health-old.txt"
  watch_health &
  health_pid=$!
fi
wait "$ui_pid"
code=$?
echo "Player exit code: $code"
ui_pid=""
### Settings chose another music folder, and everything starts again with it. Signals that
### cleanup ignores would stay ignored in the new shell.
if [ "$code" = 3 ]; then
  cleanup
  trap - HUP INT TERM
  exec bash "$0"
fi
