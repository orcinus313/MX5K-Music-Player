#!/bin/bash
set -euo pipefail

export TZ=UTC LC_ALL=C SOURCE_DATE_EPOCH=1795392000
cd /buildroot
make O=/build BR2_EXTERNAL=/project/br2-external BR2_DL_DIR=/dl gkd350h_ultra_defconfig
make O=/build BR2_DL_DIR=/dl BR2_CMAKE=/cmake/bin/cmake BR2_JLEVEL=7 -j7 all
make O=/build BR2_DL_DIR=/dl BR2_CMAKE=/cmake/bin/cmake BR2_JLEVEL=7 legal-info
