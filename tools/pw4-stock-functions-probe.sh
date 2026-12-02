#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Name: Readom PW4 Stock Functions Probe
# Author: Readom
#
# Runs on a stock Kindle Paperwhite 4 (5.15.1.1 or another 4.1.15-lab126
# firmware), from the library, as root. Read-only: it reads /proc and /dev/mem
# and writes one folder on the user store. It does not load a module, change a
# partition or touch the boot chain.
#
# The handoff module hashes three stock kernel functions before it jumps
# (boot/handoff/native-handoff-pw4.h): pm_test_show, l2c210_flush_all and
# l2c310_disable. This script dumps the two pages around each of them plus the
# full symbol table; tools/pw4-profile.py on the computer slices the function
# out by the next symbol's address and fills boot/profiles/pw4-5.15.1.1.json.
#
# Output: /mnt/us/readom-pw4-profile/
#   report.txt              /proc/version, /proc/cmdline, cpuinfo, symbol addresses
#   kallsyms.txt            the full table (real addresses only if kptr_restrict=0)
#   mem-<name>-<addr>.bin   two 4 KiB pages of /dev/mem at that symbol

set -eu
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH LC_ALL=C

if [ ! -d /mnt/us/documents ] || [ ! -r /proc/version ]; then
    echo 'Run this from the Kindle library, not over USB.' >&2
    exit 1
fi

out=/mnt/us/readom-pw4-profile
mkdir -p "$out"
rm -f "$out"/mem-*.bin "$out"/kallsyms.txt "$out"/report.txt "$out"/complete.txt

report=$out/report.txt
{
    printf 'Readom PW4 stock functions probe v1\n'
    date -u 2>/dev/null || true
    uname -a
    printf '\n[version]\n'
    cat /proc/version
    printf '\n[cmdline]\n'
    cat /proc/cmdline
    printf '\n[cpuinfo]\n'
    grep -E '^(Processor|model name|CPU architecture|CPU part|CPU revision|Features)[[:space:]]*:' /proc/cpuinfo || true
    printf '\n[kptr_restrict]\n'
    cat /proc/sys/kernel/kptr_restrict 2>/dev/null || echo unknown
    printf '\n[symbols]\n'
} > "$report"

# kptr_restrict=0 is what the stock PW4 kernels have; with anything else
# kallsyms prints zeros and there is nothing to hash.
kptr=$(cat /proc/sys/kernel/kptr_restrict 2>/dev/null || echo 1)
case "$kptr" in
    0) ;;
    *) printf 'STOP kptr_restrict=%s: addresses are hidden, cannot probe\n' "$kptr" >> "$report"
       exit 1 ;;
esac

cat /proc/kallsyms > "$out/kallsyms.txt"

for name in pm_test_show l2c210_flush_all l2c310_disable; do
    addr=$(awk -v n="$name" '$3 == n { print $1; exit }' "$out/kallsyms.txt")
    if [ -z "$addr" ] || [ "$addr" = "00000000" ]; then
        printf '%s: not found\n' "$name" >> "$report"
        continue
    fi
    # Lowmem is identity-mapped on this 2G/2G kernel, so the virtual address is
    # the physical one /dev/mem wants. Round down to a 4 KiB page and take two.
    page=${addr%???}
    printf '%s: %s page 0x%s\n' "$name" "$addr" "$page" >> "$report"
    dd if=/dev/mem of="$out/mem-$name-$addr.bin" bs=4096 skip=$((0x$page)) count=2 2>> "$report" || true
done

printf 'complete=1\n' > "$out/complete.txt"
printf 'Probe saved to %s. Copy that folder off the Kindle, then run tools/pw4-profile.py.\n' "$out"
