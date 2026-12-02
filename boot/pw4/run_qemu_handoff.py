#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the exact PW4 RAM payload at the ARM kernel entry in QEMU vexpress-a9."""

import argparse
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import time

from build_abi_probe import panel_calibration_offsets, target_plan
from prepare_ram_boot import (FDT_START, INITRD_START, KERNEL_START, RAM_END, RAM_START,
                              PANEL_CALIBRATION, elf_sections, fdt_cells, require, round_up, sha, symbols)

HERE = Path(__file__).resolve().parent
HANDOFF = HERE.parent / 'handoff'
PAGE = 4096
BOOT = 0x90000000
CONTROL = 0x90100000
OLD_TTBR = 0x90200000
NEW_TTBR = 0x90204000
SOURCE = 0x91000000
LIST = 0x92000000
ARM_DT_MACHINE = 0xffffffff


def put_words(values):
    return struct.pack(f'<{len(values)}I', *values)


def page_table(entries):
    table = [0] * 4096
    for address, attributes in entries:
        table[address >> 20] = address | attributes
    return put_words(table)


def compile_fixture(work, cross):
    image = work / 'arm-handoff.elf'
    binary = work / 'arm-handoff.bin'
    subprocess.run([cross + 'gcc', '-nostdlib', '-static', '-marm',
                    '-DPW3_CONTROLLED_HANDOFF', f'-DOLD_TTBR={OLD_TTBR:#x}',
                    f'-DNEW_TTBR={NEW_TTBR:#x}', f'-DCONTROL_PHYS={CONTROL:#x}',
                    f'-Wl,-Ttext={BOOT:#x},-e,_start,--build-id=none',
                    str(HERE / 'qemu-handoff.S'), str(HANDOFF / 'cache-ops.S'),
                    str(HANDOFF / 'transition.S'), '-o', str(image)], check=True)
    subprocess.run([cross + 'objcopy', '-j', '.text', '-O', 'binary', str(image), str(binary)], check=True)
    sym = symbols(cross + 'nm', image)
    text = elf_sections(image)['.text']['address']
    start, end = sym['pw3_transition_start'], sym['pw3_transition_end']
    blob = binary.read_bytes()[start - text:end - text]
    params = sym['pw3_transition_params'] - start
    require(0 < params and params + 72 == len(blob) <= PAGE, 'unexpected transition parameter layout')
    halt = params - 4
    require(struct.unpack_from('<I', blob, halt)[0] == 0xeafffffe, 'missing transition halt loop')
    entry = sym['pw3_enter_private_mapping']
    for line in subprocess.check_output([cross + 'nm', '-S', str(image)], text=True).splitlines():
        fields = line.split()
        if len(fields) == 4 and fields[-1] == 'pw3_enter_private_mapping':
            switch_halt = entry + int(fields[1], 16) - 4
            break
    else:
        raise RuntimeError('missing size of the private TTBR entry routine')
    require(struct.unpack_from('<I', binary.read_bytes(), switch_halt - text)[0] == 0xeafffffe,
            'missing private TTBR halt loop')
    return image, blob, params, CONTROL + halt, sym['qemu_handoff_ready'], entry, switch_halt


def copy_list(segments):
    entries = []
    source = SOURCE
    for address, data in segments:
        entries.append(address | 1)
        for _ in range(0, len(data), PAGE):
            entries.append(source | 8)
            source += PAGE
    entries.append(4)
    return entries


def run_case(work, fixture, segments, name, expected_state, mutate, raw_kernel=None, cache_guard=False):
    image, blob, params, halt, ready, switch, switch_halt = fixture
    entries = copy_list(segments)
    copied_pages = sum(len(data) for _, data in segments) // PAGE
    original_budget = len(entries) + 1
    budget = mutate(entries, original_budget)
    # Split inside the kernel segment to exercise following the physical link.
    split = len(entries) // 2
    first = put_words(entries[:split] + [(LIST + PAGE) | 2]).ljust(PAGE, b'\0')
    second = put_words(entries[split:]).ljust(PAGE, b'\0')
    require(len(first) == len(second) == PAGE, 'QEMU fixture copy list exceeds two pages')
    table = [LIST, KERNEL_START, ARM_DT_MACHINE, FDT_START, RAM_START, RAM_END, budget, CONTROL, len(segments)]
    for address, data in segments:
        table.extend((address, address + len(data)))
    table.extend((copied_pages, 0, 0))
    control = blob[:params] + put_words(table)
    loads = {'control': (CONTROL, control), 'list': (LIST, first + second),
             'old-ttbr': (OLD_TTBR, page_table([(BOOT, 0x40e)])),
             'new-ttbr': (NEW_TTBR, page_table([(BOOT, 0x40e), (CONTROL, 0x406)])),
             'source': (SOURCE, b''.join(data for _, data in segments))}
    sock = work / 'gdb.sock'
    command = ['qemu-system-arm', '-machine', 'vexpress-a9', '-cpu', 'cortex-a9', '-m', '1024',
               '-smp', '1', '-nodefaults', '-display', 'none', '-monitor', 'none', '-nic', 'none',
               '-S', '-gdb', f'unix:{sock},server=on,wait=off', '-device', f'loader,file={image},cpu-num=0']
    for filename, (address, data) in loads.items():
        path = work / filename
        path.write_bytes(data)
        command += ['-device', f'loader,file={path},addr={address:#x},force-raw=on']
    stderr = work / f'{name}-qemu.log'
    # The two section tables deliberately never map the source/list or target
    # sections. Reaching the real target implies the MMU was taken off first.
    debugger = ['set confirm off', 'set architecture arm', f'target remote {sock}',
                f'hbreak *{ready:#x}', 'continue',
                'printf "PW4_START %08x %08x %08x %08x\\n", $r0, $r1, $r2, $cpsr',
                'printf "PW4_TTBR_START %08x %08x\\n", $TTBR0_EL1, $TTBR0_EL1_S', 'delete breakpoints']
    if cache_guard:
        debugger.extend([f'hbreak *{switch_halt:#x}', f'set $pc = {switch:#x}'])
    else:
        debugger.extend([f'hbreak *{KERNEL_START:#x}', f'hbreak *{halt:#x}'])
    debugger.extend(['continue',
                     'printf "PW4_END %08x %08x %08x %08x %08x\\n", $pc, $r0, $r1, $r2, $cpsr',
                     'printf "PW4_CP15_END %08x %08x %08x %08x\\n", $TTBR0_EL1, $TTBR0_EL1_S, $SCTLR, $SCTLR_S'])
    if not cache_guard:
        debugger.append(f'dump binary memory {work / "parameters"} {CONTROL + params:#x} {CONTROL + len(control):#x}')
        for index, (address, data) in enumerate(segments):
            debugger.append(f'dump binary memory {work / f"destination-{index}"} {address:#x} {address + len(data):#x}')
    if raw_kernel is not None:
        # The decompressor relocates itself, writes Image at the original
        # entry, and branches back. Stop again before the main kernel runs.
        debugger.extend(['delete breakpoints', f'hbreak *{KERNEL_START:#x}', 'continue',
                         'printf "PW4_DECOMPRESSED %08x %08x %08x %08x %08x\\n", $pc, $r0, $r1, $r2, $cpsr',
                         f'dump binary memory {work / "decompressed"} {KERNEL_START:#x} {KERNEL_START + len(raw_kernel):#x}'])
        for index, (address, data) in enumerate(segments[1:], 1):
            debugger.append(f'dump binary memory {work / f"decompressed-{index}"} {address:#x} {address + len(data):#x}')
    debugger.append('disconnect')
    gdb_script = work / 'commands.gdb'
    gdb_script.write_text('\n'.join(debugger) + '\n')
    with stderr.open('wb') as log, subprocess.Popen(command, stdout=log, stderr=log) as qemu:
        try:
            for _ in range(100):
                if sock.exists() or qemu.poll() is not None:
                    break
                time.sleep(0.05)
            require(sock.exists(), f'{name}: QEMU socket unavailable: {stderr.read_text()}')
            result = subprocess.run(['gdb-multiarch', '-nx', '-batch', '-x', str(gdb_script), str(image)],
                                    timeout=25, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        finally:
            qemu.terminate()
            try:
                qemu.wait(timeout=3)
            except subprocess.TimeoutExpired:
                qemu.kill()
                qemu.wait()
            sock.unlink(missing_ok=True)
    output = result.stdout
    require(result.returncode == 0, f'{name}: debugger failed: {output}')
    start = re.search(r'^PW4_START (.+)$', output, re.M)
    ttbr_start = re.search(r'^PW4_TTBR_START (.+)$', output, re.M)
    finish = re.search(r'^PW4_END (.+)$', output, re.M)
    cp15_end = re.search(r'^PW4_CP15_END (.+)$', output, re.M)
    require(start and ttbr_start and finish and cp15_end, f'{name}: missing CPU snapshots: {output}')
    control_pc, next_ttbr, sctlr, cpsr = (int(value, 16) for value in start[1].split())
    require((control_pc, next_ttbr) == (CONTROL, NEW_TTBR) and sctlr & 0x1005 == 0x1005
            and cpsr & 0xff == 0xd3, f'{name}: unexpected cached CPU starting state')
    end_pc, r0, r1, r2, end_cpsr = (int(value, 16) for value in finish[1].split())
    initial_tables = [int(value, 16) for value in ttbr_start[1].split()]
    require(initial_tables.count(OLD_TTBR | 0x59) == 1, f'{name}: could not identify the active CP15 bank')
    bank = initial_tables.index(OLD_TTBR | 0x59)
    registers = [int(value, 16) for value in cp15_end[1].split()]
    if cache_guard:
        require(end_pc == switch_halt and registers[bank] == OLD_TTBR | 0x59
                and registers[2 + bank] & 0x1005 == 0x1005, f'{name}: cache guard failed to stop before TTBR switch')
        return {'case': name, 'status': 'cache-on-rejected', 'pc': hex(end_pc), 'sctlr': hex(registers[2 + bank])}
    require(registers[bank] == NEW_TTBR and not registers[2 + bank] & 0x1005,
            f'{name}: transition did not install the private TTBR and disable the MMU and both caches')
    words = struct.unpack('<18I', (work / 'parameters').read_bytes())
    good = expected_state == 0xa3
    require(end_pc == (KERNEL_START if good else halt) and words[-1] == expected_state,
            f'{name}: unexpected stop {end_pc:#x}, status {words[-1]:#x}')
    require(words[-2] == (copied_pages if good else 0), f'{name}: wrong page count')
    if good:
        require((r0, r1, r2, end_cpsr & 0xff) == (0, ARM_DT_MACHINE, FDT_START, 0xd3),
                f'{name}: wrong ARM DT boot registers')
    for index, (_, data) in enumerate(segments):
        expected = data if good else bytes(len(data))
        require((work / f'destination-{index}').read_bytes() == expected, f'{name}: destination {index} differs')
    outcome = {'case': name, 'status': hex(words[-1]), 'pages_copied': words[-2], 'pc': hex(end_pc),
               'r2': hex(r2) if good else None, 'sctlr': hex(registers[2 + bank])}
    if raw_kernel is not None:
        decompressed = re.search(r'^PW4_DECOMPRESSED (.+)$', output, re.M)
        require(decompressed, f'{name}: missing decompressed entry: {output}')
        pc, r0, r1, r2, cpsr = (int(value, 16) for value in decompressed[1].split())
        require((pc, r0, r1, r2, cpsr & 0xff) == (KERNEL_START, 0, ARM_DT_MACHINE, FDT_START, 0xd3),
                f'{name}: wrong registers after decompression')
        require((work / 'decompressed').read_bytes() == raw_kernel, f'{name}: decompressed Image bytes differ')
        for index, (_, data) in enumerate(segments[1:], 1):
            require((work / f'decompressed-{index}').read_bytes() == data, f'{name}: decompressor touched segment {index}')
        outcome['decompressed_bytes'] = len(raw_kernel)
        outcome['decompressed_sha256'] = sha(raw_kernel)
    return outcome


def replace_word(index, word):
    def mutate(entries, budget):
        entries[index] = word
        return budget
    return mutate


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel-source', 'kernel-output', 'ram-payload', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--cross-compile', required=True)
    parser.add_argument('--transition-blob', type=Path, help='write the tested, unpopulated control-page code')
    args = parser.parse_args()
    require(not args.output.exists(), f'output already exists: {args.output}')
    if args.transition_blob is not None:
        require(args.transition_blob.resolve() != args.output.resolve() and not args.transition_blob.exists(),
                f'invalid or existing transition output: {args.transition_blob}')
    _, payload = target_plan(args.ram_payload, args.kernel_source, args.kernel_output, args.cross_compile, True)
    addresses = (KERNEL_START, INITRD_START, FDT_START)
    files = ('zImage', 'initramfs.cpio.gz', 'test.dtb')
    segments, offset = [], 0
    for address, filename in zip(addresses, files):
        length = round_up((args.ram_payload / filename).stat().st_size, PAGE)
        segments.append((address, payload[offset:offset + length]))
        offset += length
    require(offset == len(payload), 'staging sizes differ from the payload')
    raw_kernel = (args.kernel_output / 'arch/arm/boot/Image').read_bytes()
    receipt = json.loads((args.ram_payload / 'build-result.json').read_text())
    with tempfile.TemporaryDirectory(prefix='pw4-qemu-') as directory:
        work = Path(directory)
        fixture = compile_fixture(work, args.cross_compile)
        results = [run_case(work, fixture, segments, 'valid', 0xa3, lambda _entries, budget: budget, raw_kernel),
                   run_case(work, fixture, segments, 'premature-end', 0xeb, replace_word(0, 4)),
                   run_case(work, fixture, segments, 'target-outside-regions', 0xe8, replace_word(0, 0x89000001)),
                   run_case(work, fixture, segments, 'exhausted-budget', 0xe2, lambda _entries, _budget: 1),
                   run_case(work, fixture, segments, 'cached-entry', None, lambda _entries, budget: budget, cache_guard=True)]
        if receipt.get('panel_waveform_sha256'):
            tree = args.ram_payload / 'test.dtb'
            calibrated = bytearray(tree.read_bytes())
            offsets = panel_calibration_offsets(tree, calibrated)
            expected = ((-2500000) & 0xffffffff, 7)
            for location, value in zip(offsets, expected):
                struct.pack_into('>I', calibrated, location, value)
            test_tree = work / 'calibrated.dtb'
            test_tree.write_bytes(calibrated)
            require(all(fdt_cells(test_tree, '/chosen', name) == (value,)
                        for name, value in zip(PANEL_CALIBRATION, expected)), 'calibrated FDT fields do not round trip')
            patched = segments[:-1] + [(FDT_START, bytes(calibrated).ljust(len(segments[-1][1]), b'\0'))]
            results.append(run_case(work, fixture, patched, 'panel-calibration', 0xa3,
                                    lambda _entries, budget: budget, raw_kernel))
    blob, parameters_offset = fixture[1:3]
    report = {'payload_sha256': sha(payload), 'qemu_machine': 'vexpress-a9', 'cases': results,
              'transition_sha256': sha(blob), 'parameters_offset': parameters_offset,
              'scope': 'Checks the shared ARM transition and actual zImage decompression up to the main kernel entry.'}
    if args.transition_blob is not None:
        with args.transition_blob.open('xb') as output:
            output.write(blob)
    with args.output.open('x') as output:
        json.dump(report, output, indent=2)
        output.write('\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, ValueError, OSError, subprocess.SubprocessError) as error:
        raise SystemExit(str(error))
