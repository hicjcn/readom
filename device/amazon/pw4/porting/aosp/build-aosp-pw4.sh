#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# Build the Readom PW4 Android 8.1 image (systemimage + ramdisk) on a native
# x86_64 Ubuntu 18.04 host, from the 5.15.1.1 kernel build's modules.
#
# Runs inside the pw4-aosp81 container (see ../README.md). AOSP is the tree
# synced with repo init -u .../platform/manifest -b android-8.1.0_r81.
set -euo pipefail
cd "${AOSP:?}"
export OUT_DIR=${OUT_DIR:-"$PWD/out"}
export PW3_BUILD_DATETIME=${PW3_BUILD_DATETIME:-$(date +%s)}
export PW3_BUILD_VERSION=${PW3_BUILD_VERSION:-}
job_dir="$OUT_DIR/readom-pw4"
mkdir -p "$job_dir"
exec 9>"$job_dir/build.lock"
flock -n 9
started=$(date -u +%Y-%m-%dT%H:%M:%SZ)
record() {
    python3 - "$job_dir" "$started" "$1" "$2" <<'PY'
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import time

directory, started, state, status = sys.argv[1:]
directory = Path(directory)

def sha(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1048576), b''):
            digest.update(block)
    return digest.hexdigest()

job = {
    'product': 'pw4', 'started_utc': started, 'recorded_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
    'state': state, 'exit_code': int(status) if status else None,
    'variant': 'userdebug', 'installclean': False,
    'build_datetime': int(os.environ['PW3_BUILD_DATETIME']),
    'build_version': os.environ['PW3_BUILD_VERSION'] or None,
}
if state == 'completed':
    product = directory.parent / 'target/product/pw4'
    job['images'] = {name: sha(product / name) for name in ('system.img', 'ramdisk.img')}
    job['log_sha256'] = sha(directory / 'build.log')
with tempfile.NamedTemporaryFile(mode='w', dir=directory, delete=False) as stream:
    json.dump(job, stream, indent=2)
    stream.write('\n')
os.replace(stream.name, directory / 'job.json')
PY
}
record running ''
printf 'PW4 build log at %s\n' "$job_dir/build.log"
exec 3>&1
exec >"$job_dir/build.log" 2>&1
trap 'status=$?; if (( status != 0 )); then record failed "$status"; fi' EXIT

export LC_ALL=C USER=u
export PW3_BUILD_GOROOT="${GOROOT_1108:?}"
export JAVA_HOME=/usr/lib/jvm/java-8-openjdk-amd64
export PATH="$JAVA_HOME/bin:$PATH"
export JACK_SERVER_VM_ARGUMENTS=${JACK_SERVER_VM_ARGUMENTS:-"-Dfile.encoding=UTF-8 -XX:+TieredCompilation -Xmx8g"}
export ANDROID_DATA="$OUT_DIR/host-android-data"
mkdir -p "$ANDROID_DATA"

# Oreo's envsetup reads optional shell variables without testing for unset.
set +u
source build/envsetup.sh
lunch pw4-userdebug
set -u
J="${JOBS:-8}"
make -j"$J" init adbd pw3-testfile-init pw3-init-check pw3-usb-check sepolicy simg2img 9>&-
make -j"$J" systemimage 9>&-
rm -f "$OUT_DIR/target/product/pw4/ramdisk.img"
make -j"$J" ramdisk 9>&-
record completed 0
printf 'PW4 build receipt at %s\n' "$job_dir/job.json" >&3
