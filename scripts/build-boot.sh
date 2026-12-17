#!/bin/bash
set -euo pipefail

if [[ $# -ne 3 ]]; then
    echo 'Usage: build-boot.sh PROJECT_DIR SOURCE_DIR OUTPUT_DIR' >&2
    exit 2
fi
project=$(realpath "$1")
sources=$(realpath "$2")
output=$(realpath "$3")
files="$project/br2-external/board/gkd350h-ultra/uboot"
work="$output/work"
mkdir "$work"
mkdir "$output/images"
cp -a "$sources/src/u-boot-2026.04" "$work/u-boot"
tfa="$sources/src/arm-trusted-firmware-2.14.0"
uboot="$work/u-boot"
cross=aarch64-linux-gnu-
export TZ=UTC LC_ALL=C SOURCE_DATE_EPOCH=1795392000

make -C "$tfa" "BUILD_BASE=$work/tfa" PLAT=rk3576 "CROSS_COMPILE=$cross" \
    DEBUG=0 BUILD_STRING=gkd-music-phase4a \
    'BUILD_MESSAGE_TIMESTAMP="00:00:00, Nov 23 2026"' -j"${JOBS:-4}" bl31
bl31="$work/tfa/rk3576/release/bl31/bl31.elf"
cp "$bl31" "$output/images/bl31.elf"

cp "$files/rk3576-gkd350h-ultra.dts" "$uboot/dts/upstream/src/arm64/rockchip/"
cp "$files/rk3576-gkd350h-ultra-u-boot.dtsi" "$uboot/arch/arm/dts/"
make -C "$uboot" "O=$work/uboot" "CROSS_COMPILE=$cross" HOSTCC=gcc HOSTCXX=g++ rock-4d-rk3576_defconfig
config="$work/uboot/.config"
"$uboot/scripts/config" --file "$config" \
    --set-str DEFAULT_DEVICE_TREE rockchip/rk3576-gkd350h-ultra \
    --set-str DEFAULT_FDT_FILE rk3576-gkd350h-ultra.dtb \
    --set-str OF_LIST rockchip/rk3576-gkd350h-ultra \
    --set-str SPL_OF_LIST rockchip/rk3576-gkd350h-ultra \
    --disable ROCKCHIP_SPI_IMAGE --disable ROCKCHIP_SFC \
    --disable SPL_SPI --disable SPL_SPI_FLASH_SUPPORT --disable SPL_SPI_LOAD \
    --disable SPI_FLASH --disable SUPPORT_EMMC_RPMB \
    --disable ENV_IS_IN_MMC --disable ENV_IS_IN_SPI_FLASH --enable ENV_IS_NOWHERE \
    --disable NET --disable USB --disable PCI --disable NVME \
    --disable EFI_LOADER --disable TOOLS_MKEFICAPSULE \
    --disable PHY_ROCKCHIP_USBDP --disable PHY_ROCKCHIP_INNO_USB2 \
    --disable BOOTSTD_BOOTCOMMAND --enable USE_BOOTCOMMAND \
    --enable CMD_SYSBOOT --enable CMD_EXT2 --enable CMD_EXT4 \
    --set-str BOOTCOMMAND 'sysboot mmc 0:1 ext2 ${scriptaddr} /extlinux/extlinux.conf'
make -C "$uboot" "O=$work/uboot" "CROSS_COMPILE=$cross" HOSTCC=gcc HOSTCXX=g++ olddefconfig
grep -Fx 'CONFIG_DEFAULT_DEVICE_TREE="rockchip/rk3576-gkd350h-ultra"' "$config"
grep -Fx 'CONFIG_ENV_IS_NOWHERE=y' "$config"
grep -Fx 'CONFIG_BOOTCOMMAND="sysboot mmc 0:1 ext2 ${scriptaddr} /extlinux/extlinux.conf"' "$config"
test -z "$(grep -E '^CONFIG_(ENV_IS_IN_MMC|ENV_IS_IN_SPI_FLASH|ROCKCHIP_SPI_IMAGE|SPL_SPI_LOAD)=' "$config")"
ddr="$sources/downloads/rkbin-rk3576_ddr_lp4_2112MHz_lp5_2736MHz_v1.13.bin"
make -C "$uboot" "O=$work/uboot" "CROSS_COMPILE=$cross" HOSTCC=gcc HOSTCXX=g++ "BL31=$bl31" \
    "ROCKCHIP_TPL=$ddr" -j"${JOBS:-4}"
for name in u-boot-rockchip.bin u-boot.dtb u-boot.itb idbloader.img; do
    cp "$work/uboot/$name" "$output/images/"
done
cp "$work/uboot/spl/u-boot-spl" "$output/images/"
cp "$config" "$output/uboot.config"
"$work/uboot/tools/dumpimage" -l "$output/images/u-boot.itb" > "$output/fit.txt"
cp "$work/uboot/simple-bin.map" "$output/binman.txt"
