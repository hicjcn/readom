#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Read a PW4 test result from the USB CDC ACM diagnostic port on a Mac."""

import argparse
import json
import os
from pathlib import Path
import re
import select
import stat
import subprocess
import termios
import time
import tty

from prepare_ram_boot import USB_PRODUCT


LINE = re.compile(rb'READOM-PW4-DIAG v1 status=(running|pass|fail) stage=([a-z_]+) checks=([0-9]{1,2}) errno=([0-9]{1,4})')
STAGES = {'mounts': 0, 'frontlight': 0, 'binder_registration': 1, 'binder_node': 1, 'binder': 1,
          'ashmem_node': 3, 'ashmem': 3,
          'epdc_module': 7, 'fb_open': 7, 'fb_mode': 7,
          'fb_geometry': 7, 'epdc_ready': 7, 'fb_map': 15, 'epdc_send': 15, 'epdc_wait': 15, 'complete': 31}
CHECKS = ('frontlight', 'binder', 'ashmem', 'epdc_ready', 'epdc_refresh')


def parse_line(line):
    match = LINE.fullmatch(line.strip(b'\r'))
    if not match:
        return None
    status, stage = (item.decode('ascii') for item in match.groups()[:2])
    checks, error = (int(item) for item in match.groups()[2:])
    if (STAGES.get(stage) != checks or error > 4095 or (status != 'fail' and error) or
            (status == 'pass') != (stage == 'complete')):
        return None
    return {'schema': 'readom-pw4-usb-results-v1', 'status': status, 'stage': stage, 'errno': error,
            'checks': {name: bool(checks & (1 << index)) for index, name in enumerate(CHECKS)}}


def find_port(initial):
    ioreg = '/usr/sbin/ioreg'
    matching = subprocess.run([ioreg, '-r', '-n', USB_PRODUCT, '-l', '-w', '0'],
                              capture_output=True, text=True, timeout=5).stdout
    locations = re.findall(r'"IOCalloutDevice" = "(/dev/cu\.usbmodem[\w.-]+)"', matching)
    if len(set(locations)) == 1:
        return Path(locations[0])
    devices = subprocess.run([ioreg, '-p', 'IOUSB', '-w', '0'], capture_output=True, text=True, timeout=5).stdout
    candidates = set(Path('/dev').glob('cu.usbmodem*')) - initial
    if USB_PRODUCT in devices and len(candidates) == 1:
        return candidates.pop()
    return None


def receive(port, deadline):
    fd = os.open(port, os.O_RDONLY | os.O_NONBLOCK | os.O_NOCTTY)
    previous = None
    pending = b''
    try:
        if not stat.S_ISCHR(os.fstat(fd).st_mode) or not os.isatty(fd):
            raise ValueError('Expected a serial character device')
        previous = termios.tcgetattr(fd)
        tty.setraw(fd, termios.TCSANOW)
        while time.monotonic() < deadline:
            ready, _, _ = select.select([fd], [], [], max(0, deadline - time.monotonic()))
            if not ready:
                return
            try:
                data = os.read(fd, 512)
            except BlockingIOError:
                continue
            if not data:
                return
            lines = (pending + data).split(b'\n')
            pending = lines.pop()[-512:]
            for line in lines:
                result = parse_line(line)
                if result is not None:
                    yield result
                    if result['status'] != 'running':
                        return
    finally:
        if previous is not None:
            try:
                termios.tcsetattr(fd, termios.TCSANOW, previous)
            except (OSError, termios.error):
                pass
        os.close(fd)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True, help='new JSON report to write')
    parser.add_argument('--port', type=Path, help='explicit serial port when auto-detection is unavailable')
    parser.add_argument('--timeout', type=float, default=180)
    args = parser.parse_args()
    if args.timeout <= 0 or args.output.exists():
        parser.error('use a positive timeout and a new output path')
    deadline = time.monotonic() + args.timeout
    initial = set(Path('/dev').glob('cu.usbmodem*'))
    last = None
    while time.monotonic() < deadline:
        port = args.port or find_port(initial)
        if port is not None:
            try:
                for result in receive(port, deadline):
                    last = result
            except FileNotFoundError:
                pass  # USB was removed between enumeration and opening it.
            if last and last['status'] != 'running':
                break
        time.sleep(0.5)
    if last is None:
        raise TimeoutError('No PW4 serial result arrived before the timeout.')
    with args.output.open('x') as report:
        json.dump(last, report, indent=2)
        report.write('\n')
    print(f"PW4 {last['status']} at {last['stage']}")
    return 0 if last['status'] in ('pass', 'fail') else 2


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        raise SystemExit(str(error))
