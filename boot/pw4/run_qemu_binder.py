#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the PW4 Android Binder driver on an isolated ARM VExpress guest."""

import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

from prepare_android_binder import UPSTREAM, UPSTREAM_SHA256


HERE = Path(__file__).resolve().parent
RELEASE = '-pw4-binder-smoke'
PASS = 'PW4_BINDER_PASS nodes=3 protocol=7 independent_managers=3 sg_roundtrip=1'
CONFIG = {
    f'CONFIG_LOCALVERSION="{RELEASE}"',
    'CONFIG_ANDROID_BINDER_IPC=y',
    'CONFIG_ANDROID_BINDER_IPC_32BIT=y',
    'CONFIG_ANDROID_BINDER_DEVICES="binder,hwbinder,vndbinder"',
    'CONFIG_DEVTMPFS=y',
}


def make_initramfs(work, source, cpio, sg_smoke, cc):
    cc_flags = [cc, '-static', '-O2', '-Wall', '-Wextra', '-Werror', '-DBINDER_IPC_32BIT',
                '-I' + str(source / 'include/uapi/linux/android')]
    subprocess.run(cc_flags + [str(HERE / 'binder-qemu-init.c'), '-o', 'init'], cwd=work, check=True)
    subprocess.run(cc_flags + [f'-DBINDER_SG_TEST_RELEASE="{RELEASE}"', str(sg_smoke),
                              '-o', 'binder-sg-smoke'], cwd=work, check=True)
    for name in ('init', 'binder-sg-smoke'):
        os.utime(work / name, (0, 0))
    listing = work / 'initramfs.list'
    listing.write_text('dir /dev 0755 0 0\nnod /dev/console 0600 0 0 c 5 1\n'
                       'dir /proc 0755 0 0\ndir /tmp 0755 0 0\n'
                       'file /init init 0755 0 0\nfile /binder-sg-smoke binder-sg-smoke 0755 0 0\n')
    archive = work / 'initramfs.cpio.gz'
    archive.write_bytes(gzip.compress(subprocess.check_output([str(cpio), '-t', '0', str(listing)],
                                                             cwd=work), mtime=0))
    return archive


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel-source', type=Path, required=True)
    parser.add_argument('--kernel-output', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True, help='new directory for console.log and result.json')
    parser.add_argument('--user-cc', default='arm-linux-gnueabi-gcc')
    parser.add_argument('--sg-smoke-source', type=Path,
                        default=HERE.parents[1] / 'tools/kernel-smoke/binder-sg-smoke.c')
    args = parser.parse_args()
    source = args.kernel_source.resolve()
    build = args.kernel_output.resolve()
    config = build / '.config'
    missing = CONFIG.difference(config.read_text().splitlines())
    if missing:
        raise ValueError('Missing isolated Binder test configuration: ' + ', '.join(sorted(missing)))
    for name, digest in UPSTREAM_SHA256.items():
        if sha256(source / name) != digest:
            raise ValueError(f'Unexpected Binder source for {name}')

    image = build / 'arch/arm/boot/zImage'
    dtb = build / 'arch/arm/boot/dts/vexpress-v2p-ca9.dtb'
    report = {
        'upstream_commit': UPSTREAM,
        'kernel_config_sha256': sha256(config),
        'kernel_sha256': sha256(image),
        'dtb_sha256': sha256(dtb),
    }
    args.output.mkdir()
    log = args.output / 'console.log'
    with tempfile.TemporaryDirectory(prefix='pw4-binder-') as directory:
        archive = make_initramfs(Path(directory), source, build / 'usr/gen_init_cpio',
                                 args.sg_smoke_source.resolve(), args.user_cc)
        report['initramfs_sha256'] = sha256(archive)
        command = ['qemu-system-arm', '-machine', 'vexpress-a9', '-cpu', 'cortex-a9', '-m', '512',
                   '-smp', '1', '-nodefaults', '-display', 'none', '-monitor', 'none', '-serial', 'stdio',
                   '-nic', 'none', '-no-reboot', '-kernel', str(image), '-dtb', str(dtb),
                   '-initrd', str(archive), '-append', 'console=ttyAMA0 rdinit=/init panic=1']
        with log.open('wb') as stream:
            try:
                run = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT,
                                     env=dict(os.environ, QEMU_AUDIO_DRV='none'), timeout=75)
            except subprocess.TimeoutExpired as error:
                raise ValueError(f'QEMU timed out. See {log}.') from error
    console = log.read_text(errors='replace')
    checks = re.search(r'binder-sg-smoke SUMMARY: checks=(\d+) failed=0;', console)
    if (run.returncode or PASS not in console or 'PW3_BINDER_SG_NORMAL_PASS' not in console or not checks
            or re.search(r'PW4_BINDER_FAIL|binder-sg-smoke (?:FAIL|REFUSED)|Kernel panic', console)):
        raise ValueError(f'Binder guest test failed. See {log}.')
    report.update({'result': 'pass', 'binder_devices': 3, 'protocol_version': 7,
                   'simultaneous_context_managers': 3, 'scatter_gather_checks': int(checks[1])})
    (args.output / 'result.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'{PASS} checks={checks[1]}')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        raise SystemExit(str(error))
