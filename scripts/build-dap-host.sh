#!/bin/bash
set -euo pipefail

if [ "$#" -ne 4 ]; then
    echo "Usage: $0 BUILDROOT_BUILD_AREA DAP_UI_SOURCE LIBMPDCLIENT_ARCHIVE OUTPUT_DIR" >&2
    exit 2
fi
project=$(cd "$(dirname "$0")/.." && pwd)
base=$(realpath "$1")
ui=$(realpath "$2")
archive=$(realpath "$3")
out=$(realpath -m "$4")
mkdir -p "$out/build" "$out/dl" "$out/sources"
printf '%s  %s\n' 35785c6d6318ade47e2c27b00fc6938f5e09d04714080fea3f5e5c522ba3e036 "$archive" |
    sha256sum -c -
if [ ! -d "$out/sources/libmpdclient-2.26" ]; then
    tar -xJf "$archive" -C "$out/sources"
fi
image=$(cat "$base/locks/container.id")
docker run --rm --user "$(id -u):$(id -g)" \
    --mount "type=bind,src=$base/src/buildroot-2026.08.2,dst=/buildroot,readonly" \
    --mount "type=bind,src=$base/src/host-cmake/cmake/data,dst=/cmake,readonly" \
    --mount "type=bind,src=$project,dst=/project,readonly" \
    --mount "type=bind,src=$ui,dst=/ui-source,readonly" \
    --mount "type=bind,src=$out/sources/libmpdclient-2.26,dst=/libmpdclient-source,readonly" \
    --mount "type=bind,src=$out/build,dst=/build" \
    --mount "type=bind,src=$out/dl,dst=/dl" \
    -e HOME=/tmp -e TZ=UTC -e LC_ALL=C --entrypoint bash "$image" -c '
        set -eu
        cd /buildroot
        make O=/build BR2_EXTERNAL=/project/br2-external BR2_DL_DIR=/dl gkd_dap_host_defconfig
        for package in GKD_DAP_UI MPD PIPEWIRE WIREPLUMBER SDL2; do
            grep -qx "BR2_PACKAGE_$package=y" /build/.config
        done
        grep -qx "# BR2_PACKAGE_MPD_TCP is not set" /build/.config
        make O=/build BR2_DL_DIR=/dl BR2_CMAKE=/cmake/bin/cmake \
            LIBMPDCLIENT_VERSION=2.26 LIBMPDCLIENT_OVERRIDE_SRCDIR=/libmpdclient-source \
            BR2_JLEVEL=12 -j4 all
    '
