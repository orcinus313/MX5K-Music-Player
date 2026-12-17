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

GAMEDIR="/$directory/ports/gkdmusic"
CONFDIR="$GAMEDIR/conf"
PIDFILE="/tmp/gkdmusic-mpd.pid"

cd "$GAMEDIR" || exit 1
exec > "$GAMEDIR/log.txt" 2>&1
mkdir -p "$CONFDIR/playlists"
chmod +x "$GAMEDIR/bin/mpd" "$GAMEDIR/bin/gkd-dap-ui" 2>/dev/null

### Music folder: conf/config.ini may name another one.
MUSIC_DIR="/$directory/music"
if [ -f "$CONFDIR/config.ini" ]; then
  custom=$(sed -n 's/^[[:space:]]*MUSIC_DIR[[:space:]]*=[[:space:]]*//p' "$CONFDIR/config.ini" | tr -d '\r' | tail -n 1)
  custom="${custom%"${custom##*[![:space:]]}"}"
  case "$custom" in
    "") ;;
    *[\"\\]*) echo "MUSIC_DIR contains a quote or backslash and was ignored: $custom" ;;
    /*) MUSIC_DIR="$custom" ;;
    *) echo "MUSIC_DIR must be an absolute path and was ignored: $custom" ;;
  esac
fi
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

### Screen-off while playing is offered only where the backlight can be switched.
BACKLIGHT=""
for light in "${GKDMUSIC_BACKLIGHT_ROOT:-/sys/class/backlight}"/*; do
  if [ -w "$light/bl_power" ]; then
    BACKLIGHT="$light"
    break
  fi
done
echo "Backlight: ${BACKLIGHT:-none}"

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
  stop_mpd "$mpd_pid"
  rm -f "$PIDFILE"
  [ -n "$RUNDIR" ] && rm -rf "$RUNDIR"
  type pm_finish >/dev/null 2>&1 && pm_finish
}
trap cleanup EXIT
trap 'exit 143' HUP INT TERM

### A launcher that was killed outright may have left its MPD playing.
[ -f "$PIDFILE" ] && stop_mpd "$(cat "$PIDFILE")"

### The socket needs a Unix file system, which the card may not have.
RUNDIR=$(mktemp -d /tmp/gkdmusic.XXXXXX) || exit 1

cat > "$RUNDIR/mpd.conf" <<EOF
music_directory "$MUSIC_DIR"
playlist_directory "$CONFDIR/playlists"
db_file "$CONFDIR/database"
state_file "$CONFDIR/state"
bind_to_address "$RUNDIR/mpd.sock"
filesystem_charset "UTF-8"
restore_paused "yes"
auto_update "$AUTO_UPDATE"
replaygain "off"
audio_output {
  type "pulse"
  name "GKD Music Player"
  server "unix:$PULSE"
  mixer_type "none"
}
EOF

env -u LD_LIBRARY_PATH "$GAMEDIR/bin/mpd" --no-daemon --stderr "$RUNDIR/mpd.conf" &
mpd_pid=$!
echo "$mpd_pid" > "$PIDFILE"
for _ in $(seq 100); do
  [ -S "$RUNDIR/mpd.sock" ] && break
  kill -0 "$mpd_pid" 2>/dev/null || { echo "MPD failed to start"; break; }
  sleep 0.1
done

BATTERY=()
for supply in /sys/class/power_supply/*; do
  if [ "$(cat "$supply/type" 2>/dev/null)" = "Battery" ] && [ -r "$supply/capacity" ]; then
    BATTERY=(--battery "$supply/capacity")
    break
  fi
done

BLANK=()
[ -n "$BACKLIGHT" ] && BLANK=(--backlight "$BACKLIGHT")

### GKD firmware v37 turns the backlight off through this hook.
WAKE=()
if [ -f /storage/.config/emulationstation/scripts/90-gkd-idle-backlight.sh ]; then
  WAKE=(--v37-backlight-wake --idle-grace-ms 12000)
fi

env -u LD_LIBRARY_PATH "$GAMEDIR/bin/gkd-dap-ui" --fullscreen --software \
  --font "$GAMEDIR/assets/NotoSansCJKjp-Regular.otf" \
  --socket "$RUNDIR/mpd.sock" --pulse-socket "$PULSE" --music-root "$MUSIC_DIR" \
  --settings "$CONFDIR/layout" --history "$CONFDIR/history" \
  --favorites "$CONFDIR/favorites" --playlist-dir "$CONFDIR/playlists" \
  "${BATTERY[@]}" "${BLANK[@]}" "${WAKE[@]}" "${UPDATE[@]}" &
ui_pid=$!
wait "$ui_pid"
echo "Player exit code: $?"
ui_pid=""
