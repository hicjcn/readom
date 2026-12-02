#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Name: Readom PW4 Handoff Probe
# Author: Readom
#
# First run of the 5.15.1.1 handoff module, PROBE ONLY. The module is built
# without the jump: it checks the Android kernel, the device tree and the
# initramfs against the profile's pins, runs one pm_test=core suspend/resume
# cycle, writes a report, unloads, and puts pm_test back. It does not jump,
# does not write a partition and does not change the stock system.
#
# The payload lives in /mnt/us/readom-probe5/ (pw4-probe, pw3_first_kernel.ko,
# zImage, public-initramfs.gz, cmdline.txt). The report is written there too.

set -u
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH LC_ALL=C

SRC=/mnt/us/readom-probe5
WORK=/tmp/readom-probe5
OUT=$SRC/probe5.txt
LOG=$SRC/probe5-shell.txt

if [ ! -d /mnt/us/documents ] || [ ! -r /proc/version ]; then
    echo 'Run this from the Kindle library, not over USB.' >&2
    exit 1
fi

mkdir -p "$SRC" 2>/dev/null || true
: > "$LOG"
command -v eips >/dev/null 2>&1 && eips 1 1 "Readom handoff probe running (do not touch)" 2>/dev/null

{
    date; uname -a; cat /proc/uptime
    echo "== before"; cat /sys/power/pm_test 2>/dev/null
    grep -E "MemFree|MemAvailable" /proc/meminfo
    cat /proc/cmdline
} >> "$LOG" 2>&1

for f in pw4-probe pw3_first_kernel.ko zImage public-initramfs.gz cmdline.txt; do
    if [ ! -r "$SRC/$f" ]; then
        echo "missing $SRC/$f" >> "$LOG"
        command -v eips >/dev/null 2>&1 && eips 1 1 "Readom probe: missing $f" 2>/dev/null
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

"$WORK/pw4-probe" "$WORK" "$OUT" >> "$LOG" 2>&1
status=$?
echo "pw4-probe exit $status" >> "$LOG"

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
    command -v eips >/dev/null 2>&1 && eips 1 1 "Readom probe: $result" 2>/dev/null
    printf '%s\n' "$result"
else
    command -v eips >/dev/null 2>&1 && eips 1 1 "Readom probe failed: see readom-probe5/probe5.txt" 2>/dev/null
    echo "probe did not reach a result; see $OUT" >&2
    exit 1
fi
