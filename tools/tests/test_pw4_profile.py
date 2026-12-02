#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""tools/pw4-profile.py: slice the three stock functions out of a probe dump.

The device probe dumps two pages around each symbol; the size is the distance
to the next text symbol in kallsyms, and the hash is of exactly those bytes.
This is what turns a 5.15.1.1 (or any other) Kindle's own memory into the
profile the handoff module pins, so the arithmetic is worth a host test.
"""
import hashlib
import importlib.util
import pathlib
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('pw4_profile', ROOT / 'tools/pw4-profile.py')
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

failures = []


def check(cond, what):
    if not cond:
        failures.append(what)


with tempfile.TemporaryDirectory() as tmp:
    folder = pathlib.Path(tmp)
    base = 0x80010000
    rows = []
    bodies = {}
    address = base
    for name, size in (('pm_test_show', 116), ('l2c210_flush_all', 96), ('l2c310_disable', 40)):
        bodies[name] = bytes((i * 7 + len(name)) & 0xff for i in range(size))
        rows.append('%08x t %s' % (address, name))
        address += size
    rows.append('%08x t after_the_three' % address)
    (folder / 'kallsyms.txt').write_text('\n'.join(rows) + '\n')
    (folder / 'report.txt').write_text(
        '[version]\nLinux version 4.1.15-lab126 (builder@eink-builds) #1 SMP PREEMPT Fri Feb 10 03:39:26 UTC 2023\n'
        '[cmdline]\nconsole=ttymxc0,115200 root=/dev/mmcblk1p8 rootwait quiet secure_cpu=1\n')
    (folder / 'complete.txt').write_text('complete=1\n')
    symbols = mod.text_symbols(rows)
    for name, body in bodies.items():
        address = next(a for a, n in symbols if n == name)
        page = address & ~0xfff
        data = bytearray(8192)
        data[address - page:address - page + len(body)] = body
        (folder / ('mem-%s-%08x.bin' % (name, address))).write_bytes(bytes(data))

    for name, body in bodies.items():
        size, digest = mod.function_bytes(folder, symbols, name)
        check(size == len(body), name + ': size is the next symbol distance')
        check(digest == hashlib.sha256(body).hexdigest(), name + ': hash is of the function bytes')

    version = mod.build_version('[version]\nLinux version 4.1.15-lab126 x #1 SMP PREEMPT Fri Feb 10 03:39:26 UTC 2023')
    check(version == '#1 SMP PREEMPT Fri Feb 10 03:39:26 UTC 2023', 'build string parsed')
    check(mod.cmdline_base('console=ttymxc0,115200 root=/dev/mmcblk1p8 rootwait quiet secure_cpu=1')
          == 'quiet secure_cpu=1', 'cmdline base drops console/root/rootwait')

if failures:
    print('\n'.join('FAIL ' + f for f in failures))
    raise SystemExit(1)
print('pw4-profile: ok')
