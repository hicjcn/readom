#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Fill a PW4 handoff profile from tools/pw4-stock-functions-probe.sh's output.

The probe dumps the symbol table and two 4 KiB pages of /dev/mem around each
function the handoff module hashes. This slices each function out by the next
text symbol's address (the same rule the 5.18.1.1.1 profile's sizes use) and
writes its SHA-256 into boot/profiles/pw4-5.15.1.1.json. It also takes the
kernel build string from /proc/version and the stock command line from
/proc/cmdline (without root=, rootwait and console=, which dd_fdt_firmware()
strips on the device).

Usage:
  tools/pw4-profile.py --probe ~/readom-pw4-profile
  tools/pw4-profile.py --probe ~/readom-pw4-profile --write
  tools/pw4-profile.py --probe ~/readom-pw4-profile --profile boot/profiles/pw4-5.15.1.1.json --write
"""
import argparse
import hashlib
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
FUNCTIONS = ('pm_test_show', 'l2c210_flush_all', 'l2c310_disable')


def text_symbols(rows):
    """(address, name) of every code symbol, sorted by address."""
    out = []
    for row in rows:
        columns = row.split()
        if len(columns) >= 3 and columns[1] in ('t', 'T'):
            try:
                out.append((int(columns[0], 16), columns[2]))
            except ValueError:
                pass
    return sorted(out)


def read_report(folder):
    report = (folder / 'report.txt').read_text(errors='replace')
    version = cmdline = None
    section = None
    for line in report.splitlines():
        if line.startswith('[') and line.endswith(']'):
            section = line[1:-1]
            continue
        if section == 'version' and line.startswith('Linux version '):
            version = line
        elif section == 'cmdline' and line.strip():
            cmdline = line.strip()
    return version, cmdline


def build_version(version_line):
    """`#1 SMP PREEMPT ...` out of /proc/version."""
    m = re.search(r'(#\d+ .*)$', version_line or '')
    return m.group(1) if m else None


def cmdline_base(cmdline):
    """The stock line without root=, rootwait and console= (dd_fdt_firmware)."""
    if not cmdline:
        return None
    keep = []
    for token in cmdline.split():
        if token == 'rootwait' or token.startswith('root=') or token.startswith('console='):
            continue
        keep.append(token)
    return ' '.join(keep)


def function_bytes(folder, symbols, name):
    address = next((a for a, n in symbols if n == name), None)
    if address is None:
        raise SystemExit('symbol %s not in kallsyms.txt' % name)
    after = [a for a, _ in symbols if a > address]
    if not after:
        raise SystemExit('no text symbol after %s' % name)
    size = min(after) - address
    dump = folder / ('mem-%s-%08x.bin' % (name, address))
    if not dump.is_file():
        raise SystemExit('missing %s' % dump.name)
    page = address & ~0xfff
    offset = address - page
    data = dump.read_bytes()
    if offset + size > len(data):
        raise SystemExit('%s: %d bytes at offset %d do not fit the %d-byte dump'
                         % (name, size, offset, len(data)))
    body = data[offset:offset + size]
    return size, hashlib.sha256(body).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--probe', type=pathlib.Path, required=True, help='folder copied off the Kindle')
    ap.add_argument('--profile', type=pathlib.Path, default=ROOT / 'boot/profiles/pw4-5.15.1.1.json')
    ap.add_argument('--write', action='store_true', help='write the profile (default: print what changed)')
    a = ap.parse_args()
    folder = a.probe
    if not (folder / 'kallsyms.txt').is_file():
        raise SystemExit('%s/kallsyms.txt is missing' % folder)
    if not (folder / 'complete.txt').is_file():
        raise SystemExit('%s/complete.txt is missing: the probe did not finish' % folder)

    symbols = text_symbols((folder / 'kallsyms.txt').read_text(errors='replace').splitlines())
    version_line, cmdline = read_report(folder)
    version = build_version(version_line)
    base = cmdline_base(cmdline)
    functions = {}
    for name in FUNCTIONS:
        size, digest = function_bytes(folder, symbols, name)
        functions[name] = {'bytes': size, 'sha256': digest}

    profile = json.loads(a.profile.read_text())
    changed = []
    if version and profile.get('stock_kernel_version') != version:
        profile['stock_kernel_version'] = version
        changed.append('stock_kernel_version')
    if base and profile.get('cmdline_base') != base:
        profile['cmdline_base'] = base
        changed.append('cmdline_base')
    if profile.get('stock_functions') != functions:
        profile['stock_functions'] = functions
        changed.append('stock_functions')

    print('kernel version: %s' % version)
    print('cmdline base:   %s' % base)
    for name in FUNCTIONS:
        print('%-18s %5d bytes  %s' % (name, functions[name]['bytes'], functions[name]['sha256']))
    print('profile: %s' % a.profile)
    if not changed:
        print('nothing to change')
        return
    print('changed: %s' % ', '.join(changed))
    if a.write:
        a.profile.write_text(json.dumps(profile, indent=2, ensure_ascii=False) + '\n')
        print('written')


if __name__ == '__main__':
    main()
