#!/bin/sh
set -eu
export HOME=/gkd-test XDG_RUNTIME_DIR=/gkd-test/run PIPEWIRE_RUNTIME_DIR=/gkd-test/run
export PULSE_SERVER=unix:/gkd-test/run/pulse/native
export DBUS_SESSION_BUS_ADDRESS=unix:path=/gkd-test/run/dbus
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy

pids=""
cleanup() {
    for child in $pids; do kill "$child" 2>/dev/null || true; done
    wait 2>/dev/null || true
}
trap cleanup EXIT
start() {
    name=$1
    shift
    "$@" >"/gkd-test/$name.log" 2>&1 &
    pids="$! $pids"
}
wait_for() {
    n=0
    until "$@"; do
        n=$((n + 1))
        [ "$n" -lt 100 ] || return 1
        sleep 0.1
    done
}

start dbus dbus-daemon --session --nofork --nopidfile --address="$DBUS_SESSION_BUS_ADDRESS"
wait_for test -S /gkd-test/run/dbus
start pipewire pipewire
wait_for test -S /gkd-test/run/pipewire-0
start wireplumber wireplumber
start pipewire-pulse pipewire-pulse
wait_for test -S /gkd-test/run/pulse/native
wait_for pactl info >/dev/null
pactl load-module module-null-sink sink_name=gkd_test_null > /gkd-test/null-module
pactl set-default-sink gkd_test_null
pactl list short sinks > /gkd-test/sinks.log
grep -q '[[:space:]]gkd_test_null[[:space:]]' /gkd-test/sinks.log

mpd --version > /gkd-test/mpd-version.log
start mpd mpd --no-daemon --stderr /gkd-test/mpd.conf
wait_for test -S /gkd-test/run/mpd
gkd-dap-ui --software --trace --font /font --exercise /gkd-test/exercise > /gkd-test/exercise.log 2>&1
grep -qx UI_EXERCISE_PASS /gkd-test/exercise.log
start ui gkd-dap-ui --software --trace --font /font \
    --socket /gkd-test/run/mpd --pulse-socket /gkd-test/run/pulse/native \
    --history /gkd-test/history
wait_for grep -q 'MPD connected=1' /gkd-test/ui.log
touch /gkd-test/ready
wait_for test -f /gkd-test/done
