#!/bin/sh
# Name: Readom PW4 Collect Board Data
# Author: Readom
# SPDX-License-Identifier: GPL-2.0-only

set -eu
umask 077
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH LC_ALL=C
B=/bin/busybox
root=/mnt/us/readom-pw4-board-data
waveform=/proc/eink/waveform/data

[ -x "$B" ] && [ -d /mnt/us/documents ] && [ "$("$B" id -u)" = 0 ] || exit 1
[ "$("$B" uname -r)" = 4.1.15-lab126 ] &&
    [ "$("$B" uname -v)" = '#1 SMP PREEMPT Fri Feb 10 03:39:26 UTC 2023' ] &&
    "$B" grep -qx 'System Software Version: 005-juno_150101_moonshine_rex-392498' /etc/version.txt || exit 1
tree=/sys/firmware/devicetree/base
[ -d "$tree" ] || tree=/proc/device-tree
"$B" tr '\000' '\n' < "$tree/compatible" | "$B" grep -qx 'amzn,imx6sll-rex' || exit 1
[ ! -d "$tree/mwan" ] || exit 1

"$B" mkdir -p "$root"
run=$("$B" mktemp -d "$root/run.XXXXXX")
latest=$("$B" mktemp "$root/.latest.XXXXXX")
trap '"$B" rm -f "$latest" "$run/.waveform.1" "$run/.waveform.2" "$run/.report"' 0
trap 'exit 1' HUP INT TERM

field() {
    if [ -r "$2" ]; then
        printf '%s=%s\n' "$1" "$("$B" tr '\n' ' ' < "$2")"
    fi
}

copy_waveform() {
    if [ ! -r "$waveform" ] || [ ! -d /sys/module/mxc_epdc_v2_fb ]; then
        printf '%s\n' result=waveform_unavailable
        return
    fi
    if ! "$B" head -c 4194305 "$waveform" > "$run/.waveform.1" ||
       ! "$B" head -c 4194305 "$waveform" > "$run/.waveform.2"; then
        printf '%s\n' result=waveform_read_failed
        return
    fi
    size=$("$B" wc -c < "$run/.waveform.1")
    if [ "$size" -lt 256 ] || [ "$size" -gt 4194304 ]; then
        printf '%s\n' result=waveform_size_unexpected
        return
    fi
    if ! "$B" cmp -s "$run/.waveform.1" "$run/.waveform.2"; then
        printf '%s\n' result=waveform_changed
        return
    fi
    digest=$("$B" sha256sum "$run/.waveform.1") || return 1
    "$B" mv "$run/.waveform.1" "$run/panel-waveform.fw" || return 1
    printf 'waveform_bytes=%s\nwaveform_sha256=%s\nresult=board_data_collected\n' "$size" "${digest%% *}"
}

{
    printf '%s\n' schema=readom-pw4-board-data-v1 device=moonshine-wfo firmware=5.15.1.1
    for name in name bits_per_pixel rotate virtual_size stride modes; do
        field "fb_$name" "/sys/class/graphics/fb0/$name"
    done
    for name in max_brightness brightness actual_brightness; do
        field "frontlight_$name" "/sys/class/backlight/bl/$name"
    done
    for event in /sys/class/input/event*; do
        field "input_${event##*/}" "$event/device/name"
    done
    field power_status /sys/class/power_supply/bd71827_bat/status
    field fat_partition /sys/block/loop0/loop/backing_file
    field fat_offset /sys/block/loop0/loop/offset
    field fat_sizelimit /sys/block/loop0/loop/sizelimit
    field waveform_source /proc/eink/waveform/source
    copy_waveform
} > "$run/.report"
"$B" mv "$run/.report" "$run/report.txt"
printf '%s\n' "${run##*/}" > "$latest"
"$B" mv "$latest" "$root/latest-run.txt"
"$B" sync
