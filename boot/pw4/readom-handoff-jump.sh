#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Name: Readom PW4 Handoff Jump
# Author: Readom
#
# First real jump on 5.15.1.1, with the TEST initramfs: the handoff module is a
# full build (the jump is compiled in). It runs the same PROBE as
# "Readom PW4 Handoff Probe"; if the module says READY it commits and the
# Android kernel starts. The test initramfs runs its own PID 1, writes its
# markers and reboots after 15 seconds, so the stock system comes back on its
# own. If the kernel hangs instead, hold the power button; the kernel log is in
# the Lab126 buffer at 0x9be00000.
#
# It writes no partition and does not change the stock system.

set -u
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH LC_ALL=C

SRC=/mnt/us/readom-jump5
WORK=/tmp/readom-jump5
OUT=$SRC/jump5.txt
LOG=$SRC/jump5-shell.txt

if [ ! -d /mnt/us/documents ] || [ ! -r /proc/version ]; then
    echo 'Run this from the Kindle library, not over USB.' >&2
    exit 1
fi

mkdir -p "$SRC" 2>/dev/null || true
: > "$LOG"
command -v eips >/dev/null 2>&1 && eips 1 1 "Readom jump running (do not touch)" 2>/dev/null

{
    date; uname -a; cat /proc/uptime
    echo "== before"; cat /sys/power/pm_test 2>/dev/null
    grep -E "MemFree|MemAvailable" /proc/meminfo
    cat /proc/cmdline
} >> "$LOG" 2>&1

for f in pw4-probe pw3_first_kernel.ko zImage public-initramfs.gz cmdline.txt; do
    if [ ! -r "$SRC/$f" ]; then
        echo "missing $SRC/$f" >> "$LOG"
        command -v eips >/dev/null 2>&1 && eips 1 1 "Readom jump: missing $f" 2>/dev/null
        exit 1
    fi
done

rm -rf "$WORK"
mkdir -p "$WORK" || exit 1
for f in pw4-probe pw3_first_kernel.ko zImage public-initramfs.gz cmdline.txt; do
    cp "$SRC/$f" "$WORK/$f" || { echo "copy $f failed" >> "$LOG"; exit 1; }
done
chmod 755 "$WORK/pw4-probe"
sync
echo 1 > /proc/sys/vm/drop_caches 2>/dev/null || true

"$WORK/pw4-probe" "$WORK" "$OUT" jump >> "$LOG" 2>&1
status=$?
echo "pw4-probe exit $status" >> "$LOG"

# Reached only when the jump did not happen (refused or failed): on a commit
# this program does not return, the Android kernel takes over.
{
    echo "== after"; cat /sys/power/pm_test 2>/dev/null
    lsmod 2>/dev/null | grep pw3_first_kernel || echo "module not loaded"
    cat /proc/uptime
} >> "$LOG" 2>&1
dmesg 2>/dev/null | tail -200 | sed -E 's/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/<mac>/g' > "$SRC/dmesg-after.txt" 2>&1
rm -rf "$WORK"
sync

if [ -r "$OUT" ] && grep -q '^RESULT ' "$OUT"; then
    result=$(grep '^RESULT ' "$OUT" | tail -1)
    command -v eips >/dev/null 2>&1 && eips 1 1 "Readom jump: $result" 2>/dev/null
    printf '%s\n' "$result"
else
    command -v eips >/dev/null 2>&1 && eips 1 1 "Readom jump failed: see readom-jump5/jump5.txt" 2>/dev/null
    echo "jump did not reach a result; see $OUT" >&2
    exit 1
fi
