#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build the Readom Android kernel for a PW4 on stock firmware 5.15.1.1.
#
# The 37 patches under patches/ are the 5.18.1.1.1 series unchanged: applied in
# order they apply cleanly to the 5.15.1.1 GPL source. The stock configuration
# differs from 5.18.1.1.1 in a few symbols (the 5.15 kernel does not enable
# NAMESPACES, ZRAM or CHECKPOINT_RESTORE); android-4.1-draft.config turns them
# on, and merge_config.sh lets it win over the stock file.
#
# Usage (inside the PW4 build container, which has /work/gcc49):
#   build.sh [source] [build] [tarball] [stock-config] [draft-config] [patches]
set -eu

SRC=${1:-/work/pw4-android-515-source}
BUILD=${2:-/work/pw4-android-515-build}
TARBALL=${3:-/artifacts/linux-4.1.15-5.15.1.1.tar.gz}
STOCK_CONFIG=${4:-/artifacts/stock-device.config}
DRAFT_CONFIG=${5:-/repo/device/amazon/pw4/porting/kernel-5.15.1.1/android-4.1-draft.config}
PATCHES=${6:-/repo/device/amazon/pw4/porting/kernel-5.15.1.1/patches}

TOOLS=${READOM_ARM_TOOLS:-/work/gcc49/bin/}
JOBS=${JOBS:-$(nproc)}

rm -rf "$SRC" "$BUILD"
mkdir -p "$SRC" "$BUILD"
tar xzf "$TARBALL" -C "$SRC"

for patch in "$PATCHES"/*.patch; do
    printf 'apply %s\n' "$(basename "$patch")"
    patch -p1 -d "$SRC" --forward --silent < "$patch"
done

cd "$SRC"
KCONFIG_CONFIG="$BUILD/.config" ARCH=arm scripts/kconfig/merge_config.sh -m -O "$BUILD" \
    "$STOCK_CONFIG" "$DRAFT_CONFIG"
make O="$BUILD" ARCH=arm olddefconfig

PATH="$TOOLS:$PATH" make O="$BUILD" ARCH=arm CROSS_COMPILE=arm-linux-androidkernel- \
    HOSTCFLAGS="-Wall -O2 -fomit-frame-pointer -std=gnu89 -fcommon" \
    KCFLAGS="-fno-pic -fno-pie" -j"$JOBS" zImage modules

printf 'zImage: %s\n' "$BUILD/arch/arm/boot/zImage"
printf 'release: %s\n' "$(cat "$BUILD/include/config/kernel.release")"
