#!/bin/sh
# Name: Readom PW4 Read Boot Log
# Author: Readom
# SPDX-License-Identifier: GPL-2.0-only

set -eu
umask 077
PATH=/sbin:/bin:/usr/sbin:/usr/bin
export PATH LC_ALL=C
B=/bin/busybox
root=/mnt/us/readom-pw4-boot-log

[ -x "$B" ] && [ -d /mnt/us/documents ] && [ "$("$B" uname -r)" = 4.1.15-lab126 ] || exit 1
"$B" grep -qx 'System Software Version: 005-juno_150101_moonshine_rex-392498' /etc/version.txt || exit 1

"$B" mkdir -p "$root"
run=$("$B" mktemp -d "$root/run.XXXXXX")
report="$run/.report"
trap '"$B" rm -f "$report"' 0
trap 'exit 1' HUP INT TERM

{
    printf '%s\n' schema=readom-pw4-boot-log-v1
    if [ -r /proc/printkbuf ]; then
        printf '%s\n' buffer=available
        # Export only Readom milestones and known IPC driver messages.
        pattern='Linux version 4[.]1[.]15-pw4-panel(-usb|-file)?-test|READOM PW4 (PANEL|IPC)[ A-Za-z0-9_=:/.-]*|binder: [0-9]+:[0-9]+ ioctl [0-9a-f]+ [0-9a-f]+ returned -[0-9]+|ashmem: (initialized|failed to create slab cache|failed to register misc device)'
        "$B" grep -aoE "$pattern" /proc/printkbuf || [ "$?" -eq 1 ]
    else
        printf '%s\n' buffer=unavailable
    fi
} > "$report"
"$B" mv "$report" "$run/report.txt"
"$B" sync
