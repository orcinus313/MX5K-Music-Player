#!/bin/bash
set -euo pipefail
if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "Usage: $0 GKD_MUSIC_PLAYER_BUILD_AREA NEW_REPLAYGAIN_UI_WORK_DIRECTORY [packages|rootfs]" >&2
    exit 2
fi
mode=${3:-packages}
case "$mode" in packages|rootfs) ;; *) exit 2;; esac
base=$(realpath "$1")
work=$(realpath -m "$2")
case "$work" in
    "$base"/replaygain-ui-*) ;;
    *) echo "Use a new replaygain-ui-* directory under the build area" >&2; exit 2 ;;
esac
mkdir -m 700 "$work"
mkdir "$work/build" "$work/downloads"
project=$(cd "$(dirname "$0")/.." && pwd)
image=$(cat "$base/locks/container.id")
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -e TZ=UTC -e LC_ALL=C \
    -v "$base/src/buildroot-2026.08.2:/buildroot:ro" \
    -v "$base/src/host-cmake/cmake/data:/cmake:ro" \
    -v "$project:/project:ro" -v "$project/apps/gkd-dap-ui:/ui-source:ro" \
    -v "$base/phase4c/sources/libmpdclient-2.26:/libmpdclient-source:ro" \
    -v "$base/phase4c/sources/noto-cjk:/noto-source:ro" \
    -v "$work/build:/build" -v "$work/downloads:/dl" --entrypoint bash "$image" -c '
        set -eu
        cd /buildroot
        opts=(O=/build BR2_EXTERNAL=/project/br2-external BR2_DL_DIR=/dl
              BR2_CMAKE=/cmake/bin/cmake LIBMPDCLIENT_VERSION=2.26
              LIBMPDCLIENT_OVERRIDE_SRCDIR=/libmpdclient-source GKD_DAP_UI_VERSION=replaygain-preflight-1)
        make "${opts[@]}" gkd350h_ultra_replaygain_ui_defconfig
        if [ "$1" = rootfs ]; then
            make "${opts[@]}" -j4 BR2_JLEVEL=5 all
        else
            make "${opts[@]}" -j4 BR2_JLEVEL=5 gkd-dap-ui gkd-replaygain-worker
        fi
    ' build "$mode"
