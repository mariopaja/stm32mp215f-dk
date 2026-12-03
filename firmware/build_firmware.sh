#!/bin/sh
# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0
#
# Rebuild firmware/prebuilt/ from pinned ST sources (+ patches/tf-a).
# Only needed to change the boot firmware; normal use takes the prebuilt files.
#
# usage: build_firmware.sh [work dir]   (default: ./firmware-src next to the repo)
# env:   CROSS_COMPILE  aarch64 bare-metal prefix (default: Zephyr SDK 1.0.0)
set -eu

FW=$(cd "$(dirname "$0")" && pwd)
WORK=${1:-$(dirname "$FW")/../firmware-src}
OUT=$FW/prebuilt
CC=${CROSS_COMPILE:-$HOME/zephyr-sdk-1.0.0/gnu/aarch64-zephyr-elf/bin/aarch64-zephyr-elf-}
J=$(nproc)

TFA_URL=https://github.com/STMicroelectronics/arm-trusted-firmware
TFA_REV=2b8feb9eee64107070cb0143931ae659b7b55d0e   # v2.14-stm32mp
OPTEE_URL=https://github.com/STMicroelectronics/optee_os
OPTEE_REV=e7f999a40ee2f81337a8cf74023f03a356da5d6f # 4.8.0-stm32mp
UBOOT_URL=https://github.com/STMicroelectronics/u-boot
UBOOT_REV=89a83818f9c0412006b549563511a46acb1429ba # v2026.04-stm32mp

fetch() { # dir url rev
	[ -d "$1/.git" ] && return
	git init -q "$1"
	git -C "$1" fetch -q --depth 1 "$2" "$3"
	git -C "$1" checkout -q FETCH_HEAD
}

mkdir -p "$WORK" "$OUT"/sd "$OUT"/usb "$OUT"/flasher
fetch "$WORK/tf-a" $TFA_URL $TFA_REV
fetch "$WORK/optee" $OPTEE_URL $OPTEE_REV
fetch "$WORK/u-boot" $UBOOT_URL $UBOOT_REV
# Always start from the pinned commit, so every patch in patches/tf-a applies
git -C "$WORK/tf-a" reset -q --hard $TFA_REV
git -C "$WORK/tf-a" -c user.name=build -c user.email=build@localhost \
	am -q "$FW"/patches/tf-a/*.patch

# TF-A. LD/LTO: the Zephyr SDK gcc adds picolibc.ld when it drives the link.
tfa() { # build dir, extra make args...
	b=$1; shift
	make -C "$WORK/tf-a" -j"$J" BUILD_BASE="$b" CROSS_COMPILE="$CC" \
		LD="${CC}ld.bfd" ENABLE_LTO=0 PLAT=stm32mp2 STM32MP_LPDDR4_TYPE=1 \
		DTB_FILE_NAME=stm32mp215f-dk.dtb "$@" all >/dev/null
	echo "$WORK/tf-a/$b/stm32mp2/release"
}
copy_tfa() { # release dir, dest
	cp "$1/tf-a-stm32mp215f-dk.stm32" "$2/tf-a.stm32"
	cp "$1/bl31.bin" "$2/"
	cp "$1/fdts/stm32mp215f-dk-fw-config.dtb" "$2/fw-config.dtb"
	cp "$1/fdts/stm32mp215f-dk-bl31.dtb" "$2/bl31.dtb"
}

echo "TF-A: SD boot"
copy_tfa "$(tfa build-sd SPD=none STM32MP_SDMMC=1 STM32MP_M33_FW=1)" "$OUT/sd"
echo "TF-A: USB RAM boot"
copy_tfa "$(tfa build-usb SPD=none STM32MP_USB_PROGRAMMER=1 STM32MP_M33_FW=1)" "$OUT/usb"
echo "TF-A: USB flasher"
PROG=$(tfa build-prog SPD=opteed STM32MP_USB_PROGRAMMER=1)

echo "OP-TEE"
make -C "$WORK/optee" -j"$J" PLATFORM=stm32mp2-215F_DK CROSS_COMPILE="$CC" \
	CROSS_COMPILE64="$CC" CFG_USER_TA_TARGETS=ta_arm64 O=out >/dev/null
echo "U-Boot"
make -C "$WORK/u-boot" O=out CROSS_COMPILE="$CC" stm32mp21_defconfig >/dev/null
make -C "$WORK/u-boot" -j"$J" O=out CROSS_COMPILE="$CC" \
	DEVICE_TREE=st/stm32mp215f-dk all >/dev/null

cp "$WORK/tf-a/drivers/st/ddr/phy/firmware/bin/stm32mp2/lpddr4_pmu_train.bin" "$OUT/"
# BL2 always loads BL32 and HW_CONFIG (fw-config lists them): placeholders
printf '\0\0\0\0' > "$OUT/dummy_bl32.bin"
echo '/dts-v1/; / { };' | dtc -q -I dts -O dtb -o "$OUT/dummy_hw_config.dtb" -

PACK="python3 -I $FW/tools/pack_fip.py $WORK/tf-a"
$PACK "$OUT/fip-ddr.bin" --ddr-fw "$OUT/lpddr4_pmu_train.bin" >/dev/null
cp "$PROG/tf-a-stm32mp215f-dk.stm32" "$OUT/flasher/tf-a.stm32"
$PACK "$OUT/flasher/fip.bin" \
	--fw-config "$PROG/fdts/stm32mp215f-dk-fw-config.dtb" \
	--soc-fw "$PROG/bl31.bin" \
	--soc-fw-config "$PROG/fdts/stm32mp215f-dk-bl31.dtb" \
	--tos-fw "$WORK/optee/out/core/tee-header_v2.bin" \
	--tos-fw-extra1 "$WORK/optee/out/core/tee-pager_v2.bin" \
	--nt-fw "$WORK/u-boot/out/u-boot-nodtb.bin" \
	--hw-config "$WORK/u-boot/out/u-boot.dtb" >/dev/null
# Packing needs only the TF-A UUID headers: keep them next to the binaries
mkdir -p "$OUT/uuid"
cp "$WORK/tf-a/include/tools_share/firmware_image_package.h" \
	"$WORK/tf-a/plat/st/common/include/plat_def_fip_uuid.h" "$OUT/uuid/"

(cd "$OUT" && find . -type f ! -name SHA256SUMS | sort | xargs sha256sum > SHA256SUMS)
echo "prebuilt firmware in $OUT"
