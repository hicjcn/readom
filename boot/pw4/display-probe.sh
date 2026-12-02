#!/bin/sh
# Name: Readom PW4 Display Check
# Author: Readom
# SPDX-License-Identifier: GPL-2.0-only

set -eu
umask 077
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH LC_ALL=C
B=/bin/busybox
module=mxc_epdc_v2_fb
release=4.1.15-lab126
report_root=/mnt/us/readom-pw4-display-check

[ -x "$B" ] && [ -d /mnt/us/documents ] || exit 1
[ "$("$B" uname -r)" = "$release" ] &&
    [ "$("$B" uname -v)" = '#1 SMP PREEMPT Fri Feb 10 03:39:26 UTC 2023' ] &&
    "$B" grep -qx 'System Software Version: 005-juno_150101_moonshine_rex-392498' /etc/version.txt || exit 1
tree=/sys/firmware/devicetree/base
[ -d "$tree" ] || tree=/proc/device-tree
"$B" tr '\000' '\n' < "$tree/compatible" | "$B" grep -qx 'amzn,imx6sll-rex' || exit 1
[ ! -d "$tree/mwan" ] || exit 1

"$B" mkdir -p "$report_root"
run=$("$B" mktemp -d "$report_root/run.XXXXXX")
latest=$("$B" mktemp "$report_root/.latest.XXXXXX")
trap '"$B" rm -f "$latest" "$run/.driver.tmp" "$run/.report.tmp"' 0
trap 'exit 1' HUP INT TERM

find_module() {
    modinfo -n "$module" 2>/dev/null ||
        "$B" find "/lib/modules/$release" "/usr/lib/modules/$release" \
            -type f -name "$module.ko*" -print 2>/dev/null || true
}

copy_module() {
    [ -d "/sys/module/$module" ] || { printf '%s\n' result=module_not_loaded; return; }
    found=$(find_module | "$B" head -n 1)
    [ -n "$found" ] || { printf '%s\n' result=module_file_unavailable; return; }
    found=$("$B" readlink -f "$found") || { printf '%s\n' result=module_file_unavailable; return; }
    case "$found" in
        /lib/modules/*|/usr/lib/modules/*|/opt/*) ;;
        *) printf '%s\n' result=module_path_unrecognized; return ;;
    esac
    case "${found##*/}" in
        "$module.ko"|"$module.ko.gz"|"$module.ko.xz"|"$module.ko.zst") ;;
        *) printf '%s\n' result=module_path_unrecognized; return ;;
    esac
    if [ ! -f "$found" ] || [ ! -r "$found" ]; then
        printf '%s\n' result=module_file_unavailable
        return
    fi
    bytes=$("$B" wc -c < "$found")
    if [ "$bytes" -le 0 ] || [ "$bytes" -gt 8388608 ]; then
        printf '%s\n' result=module_size_unexpected
        return
    fi
    "$B" cp "$found" "$run/.driver.tmp" || return 1
    original=$("$B" sha256sum "$found") || return 1
    copied=$("$B" sha256sum "$run/.driver.tmp") || return 1
    if [ "${original%% *}" != "${copied%% *}" ]; then
        printf '%s\n' result=module_copy_mismatch
        return
    fi
    "$B" mv "$run/.driver.tmp" "$run/${found##*/}" || return 1
    printf 'module_file=%s\nmodule_sha256=%s\nresult=display_module_collected\n' \
        "${found##*/}" "${copied%% *}"
}

{
    printf '%s\n' schema=readom-pw4-display-check-v1 device=moonshine-wfo firmware=5.15.1.1
    for field in name bits_per_pixel rotate virtual_size stride modes; do
        file=/sys/class/graphics/fb0/$field
        if [ -r "$file" ]; then
            printf '%s=%s\n' "$field" "$("$B" tr '\n' ' ' < "$file")"
        fi
    done
    copy_module
} > "$run/.report.tmp"
"$B" mv "$run/.report.tmp" "$run/report.txt"
printf '%s\n' "${run##*/}" > "$latest"
"$B" mv "$latest" "$report_root/latest-run.txt"
"$B" sync
