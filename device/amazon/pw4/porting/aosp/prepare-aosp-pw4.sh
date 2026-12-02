#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Prepare a synced AOSP 8.1 tree for the Readom PW4 build: the patch series,
# the device trees, the PW3/PW4 hardware components and the 5.15 kernel
# modules. Run once after `repo sync`, inside the pw4-aosp81 container.
#
#   AOSP=/work/aosp-8.1 READOM=/repo \
#   KERNEL_BUILD=/work/pw4-android-515-build \
#   STRIP=/work/gcc49/bin/arm-linux-androidkernel-strip \
#   bash device/amazon/pw4/porting/aosp/prepare-aosp-pw4.sh
set -eo pipefail
AOSP=${AOSP:?}
READOM=${READOM:-/repo}
KERNEL_BUILD=${KERNEL_BUILD:?}
STRIP=${STRIP:?}
cd "$AOSP"

# 1. Readom's AOSP patch series (patches/projects.txt: project series).
grep -v '^#' "$READOM/patches/projects.txt" | while read -r project series; do
    [ -n "$project" ] || continue
    python3 "$READOM/tools/apply-patch-series.py" "$AOSP/$project" "$READOM/patches/$series"/*.patch
done
# Host ART's mmap workaround (build environment only, not a Readom patch).
host_patch="$READOM/device/amazon/pw4/porting/aosp/host-art-map-fixed-noreplace.patch"
if git -C "$AOSP/art" apply --check "$host_patch"; then
    git -C "$AOSP/art" apply "$host_patch"
else
    git -C "$AOSP/art" apply --reverse --check "$host_patch"
fi

# 2. Third-party APKs (WebView, EinkBro, Launcher3Go), device trees, hardware.
mkdir -p "$AOSP/device/amazon"
rsync -ac --delete --exclude '*.apk' --exclude '/emoji/NotoEmoji-VF.ttf' "$READOM/device/amazon/pw3/" "$AOSP/device/amazon/pw3/"
rsync -ac --delete --exclude '/porting/' "$READOM/device/amazon/pw4/" "$AOSP/device/amazon/pw4/"
python3 "$READOM/tools/fetch-prebuilts.py" --dest "$AOSP"
python3 "$READOM/device/amazon/pw4/porting/aosp/stub-pw3-hardware.py" "$AOSP/vendor/amazon/pw3-hardware"

# 3. The 5.15.1.1 kernel's modules, which the PW4 product installs under
#    /vendor/lib/modules (device/amazon/pw4/hardware/*.rc).
python3 "$READOM/device/amazon/pw4/porting/stage-pw4-hardware.py" \
    --kernel-build "$KERNEL_BUILD" --strip "$STRIP" --aosp "$AOSP"
echo 'AOSP tree prepared for pw4-userdebug'
