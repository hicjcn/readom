#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Replay split and malformed CDC ACM frames over a terminal pair."""

import os
from pathlib import Path
import pty
import subprocess
import sys
import tempfile
import time

from read_usb_results import parse_line


def main():
    assert parse_line(b'READOM-PW4-DIAG v1 status=pass stage=complete checks=7 errno=0') is None
    assert parse_line(b'READOM-PW4-DIAG v1 status=fail stage=wrong checks=7 errno=2') is None
    assert parse_line(b'READOM-PW4-DIAG v1 status=running stage=epdc_ready checks=7 errno=0')['status'] == 'running'
    master, slave = pty.openpty()
    try:
        with tempfile.TemporaryDirectory(prefix='readom-pw4-serial-') as folder:
            output = Path(folder) / 'result.json'
            cmd = [sys.executable, '-B', Path(__file__).with_name('read_usb_results.py'),
                   '--port', os.ttyname(slave), '--output', output, '--timeout', '3']
            with subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as host:
                for _ in range(12):
                    if host.poll() is not None:
                        break
                    os.write(master, b'partial line from an earlier open\r\nREADOM-PW4-DIAG v1 status=running ')
                    os.write(master, b'stage=epdc_wait checks=15 errno=0\r\nREADOM-PW4-D')
                    time.sleep(0.03)
                    os.write(master, b'IAG v1 status=pass stage=complete checks=31 errno=0\r\n')
                    time.sleep(0.08)
                stdout, stderr = host.communicate(timeout=5)
                assert host.returncode == 0 and 'PW4 pass at complete' in stdout, (stdout, stderr)
                assert '"epdc_refresh": true' in output.read_text()
    finally:
        os.close(master)
        os.close(slave)
    print('PW4 USB receiver accepted complete results over a terminal pair and rejected inconsistent frames')


if __name__ == '__main__':
    main()
