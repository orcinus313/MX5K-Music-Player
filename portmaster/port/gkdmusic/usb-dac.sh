#!/bin/sh
# Looks for a USB DAC on plumOS for the GKD Pixel2. Its only USB port normally waits for a
# charger and gives a DAC no power; the firmware's own tool turns it round, unless a charger
# is connected, and turns it back when nothing is found.
# usage: usb-dac.sh probe|removed|release   (GKDMUSIC_USB_STATE: file that marks our request)
tool=${GKDMUSIC_USB_HOST:-/usr/lib/plumos/init.d/15-usb-host-reenumerate}
mode=${GKDMUSIC_USB_MODE:-/sys/devices/platform/ff2c0000.syscon/ff2c0000.syscon:usb2-phy@100/otg_mode}
lock=${GKDMUSIC_USB_LOCK:-/run/plumos/usb-host-control.lock}
state=${GKDMUSIC_USB_STATE:?}

is_host() { [ "$(cat "$mode" 2>/dev/null)" = host ]; }

[ -x "$tool" ] || exit 0
case "$1" in
  probe)
    # Wi-Fi may already use the port, and then it is not ours to give back.
    is_host || : > "$state"
    modprobe snd-usb-audio 2>/dev/null || echo "USB DAC: driver module not loaded (built in, or missing)"
    "$tool" probe
    sleep 1
    is_host || rm -f "$state"
    echo "USB DAC: port is $(cat "$mode" 2>/dev/null), devices:"
    for name in /sys/bus/usb/devices/*-*/product; do
      [ -r "$name" ] && sed 's/^/  /' "$name"
    done
    sed 's/^/  /' /proc/asound/cards 2>/dev/null
    ;;
  removed)
    # Without this the port would keep giving power, and a charger would not charge.
    [ -e "$state" ] && "$tool" release-if-idle
    is_host || rm -f "$state"
    ;;
  release)
    [ -e "$state" ] || exit 0
    # A search that is still under way would take the port again.
    for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15; do
      [ -d "$lock" ] || break
      sleep 1
    done
    "$tool" release
    rm -f "$state"
    ;;
esac
