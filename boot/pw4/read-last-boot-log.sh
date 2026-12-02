#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Name: Readom PW4 Read Last Boot Log
# Author: Readom
#
# Copies the Lab126 persistent printk buffer (/proc/printkbuf) to the user
# store. After a software reboot that buffer holds the *previous* boot's kernel
# log, which is how the Android kernel's log is read without a serial console.
# Read-only: it reads /proc and writes one folder on the user store.

set -u
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH LC_ALL=C

if [ ! -d /mnt/us/documents ] || [ ! -r /proc/version ]; then
    echo 'Run this from the Kindle library, not over USB.' >&2
    exit 1
fi

root=/mnt/us/readom-pw4-last-boot
mkdir -p "$root" || exit 1
run=$(mktemp -d "$root/run.XXXXXX") || exit 1

{
    printf 'schema=readom-pw4-last-boot-v1\n'
    date -u 2>/dev/null || true
    printf 'current=%s\n' "$(uname -a)"
    printf 'version=%s\n' "$(cat /proc/version)"
    if [ -r /proc/printkbuf ]; then
        printf 'printkbuf=available\n'
    else
        printf 'printkbuf=unavailable\n'
    fi
} > "$run/header.txt"

if [ -r /proc/printkbuf ]; then
    cp /proc/printkbuf "$run/printkbuf.bin" 2>/dev/null || true
    # The buffer is raw printk text; drop NULs, mask MACs, keep it readable.
    tr -d '\000' < /proc/printkbuf 2>/dev/null \
        | sed -E 's/([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}/<mac>/g' > "$run/report.txt" 2>/dev/null || true
    # The lines that say whether the next kernel started and where it stopped.
    grep -aE 'Linux version|READOM|pw4|binder|ashmem|Freeing unused|Run /|Kernel panic|Oops|BUG:|Call trace|Restarting system|reboot' \
        "$run/report.txt" > "$run/summary.txt" 2>/dev/null || true
fi

printf '%s\n' "$(basename "$run")" > "$root/latest-run.txt"
sync
echo "saved to $run"
