#!/bin/bash
set -euo pipefail
if [ "$#" -ne 3 ]; then
    echo "Usage: $0 PHASE4C_WORK_AREA UI_SOURCE BUILD_SUBDIR" >&2
    exit 2
fi
project=$(cd "$(dirname "$0")/.." && pwd)
work=$(realpath "$1")
base=$(dirname "$work")
ui=$(realpath "$2")
case "$3" in build-A|build-B) ;; *) exit 2;; esac
mkdir -p "$work/$3"
(cd "$work" && sha256sum -c --quiet local-inputs.SHA256SUMS && sha256sum -c --quiet ui-source.SHA256SUMS)
image=$(cat "$base/locks/container.id")
make_target=${GKD_BUILD_TARGET:-all}
case "$make_target" in all|legal-info|show-info) ;; *) exit 2;; esac
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -e TZ=UTC -e LC_ALL=C \
    --mount "type=bind,src=$base/src/buildroot-2026.08.2,dst=/buildroot,readonly" \
    --mount "type=bind,src=$base/src/host-cmake/cmake/data,dst=/cmake,readonly" \
    --mount "type=bind,src=$project,dst=/project,readonly" \
    --mount "type=bind,src=$ui,dst=/ui-source,readonly" \
    --mount "type=bind,src=$work/sources/libmpdclient-2.26,dst=/libmpdclient-source,readonly" \
    --mount "type=bind,src=$work/sources/noto-cjk,dst=/noto-source,readonly" \
    --mount "type=bind,src=$work/$3,dst=/build" \
    --mount "type=bind,src=$work/downloads,dst=/dl" \
    --entrypoint bash "$image" -c '
        set -eu
        cd /buildroot
        if [ "$1" = all ]; then
            make O=/build BR2_EXTERNAL=/project/br2-external BR2_DL_DIR=/dl gkd350h_ultra_phase4c_defconfig
        fi
        for p in GKD_DAP_UI GKD_DAP_FONT MPD PIPEWIRE WIREPLUMBER SDL2_KMSDRM SDL2_WAYLAND MESA3D_GBM FFMPEG; do
            grep -qx "BR2_PACKAGE_$p=y" /build/.config || { echo "Missing $p" >&2; exit 1; }
        done
        grep -qx "# BR2_PACKAGE_MPD_TCP is not set" /build/.config
        make O=/build BR2_DL_DIR=/dl BR2_CMAKE=/cmake/bin/cmake \
            LIBMPDCLIENT_VERSION=2.26 LIBMPDCLIENT_OVERRIDE_SRCDIR=/libmpdclient-source \
            BR2_JLEVEL=4 -j4 "$1"
    ' build "$make_target"
