#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Package the stock PW4 page-table probe for a validated RAM boot payload."""

import argparse
import base64
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile

from prepare_ram_boot import (FDT_START, INITRD_START, KERNEL_START, PANEL_CALIBRATION, PANEL_CMDLINE, RAM_END,
                              RAM_START, STORAGE_CMDLINE, USB_CMDLINE, check_file_emmc, check_frontlight_config,
                              check_storage_fdt, decompressor_footprint, fdt_cells, round_up, validate_ranges)

HERE = Path(__file__).resolve().parent


def panel_calibration_offsets(path, fdt):
    offsets = []
    for name, sentinel in PANEL_CALIBRATION.items():
        word = struct.pack('>I', sentinel)
        offset = fdt.find(word)
        if (fdt_cells(path, '/chosen', name) != (sentinel,) or offset < 0 or offset % 4
                or fdt.count(word) != 1):
            raise ValueError(f'Combined test has an invalid calibration slot for {name}')
        offsets.append(offset)
    return tuple(offsets)


def target_plan(payload, source, build, cross, stage, rehearse=False):
    receipt = json.loads((payload / 'build-result.json').read_text())
    if (receipt['model'] != 'PW4 Wi-Fi (Moonshine WFO)' or receipt['stock_firmware'] != '5.15.1.1'
            or int(receipt['entry'], 0) != KERNEL_START or int(receipt['r2_fdt'], 0) != FDT_START):
        raise ValueError('RAM payload has the wrong PW4 firmware or physical entry addresses.')
    paths = [payload / name for name in ('zImage', 'initramfs.cpio.gz', 'test.dtb')]
    kernel, initrd, fdt = [path.read_bytes() for path in paths]
    for path, data in zip(paths, (kernel, initrd, fdt)):
        if hashlib.sha256(data).hexdigest() != receipt['sha256'][path.name]:
            raise ValueError(f'RAM payload changed: {path.name}')
    actual, footprint = decompressor_footprint(source, build, cross)
    if kernel != actual or not 0 < len(initrd) <= 40 << 20 or not 40 <= len(fdt) <= 65536:
        raise ValueError('RAM payload differs from this kernel build or exceeds its size bounds.')
    if (fdt_cells(paths[-1], '/memory', 'reg') != (RAM_START, RAM_END - RAM_START)
            or fdt_cells(paths[-1], '/chosen', 'linux,initrd-start') != (INITRD_START,)
            or fdt_cells(paths[-1], '/chosen', 'linux,initrd-end') != (INITRD_START + len(initrd),)):
        raise ValueError('FDT memory or initramfs cells differ from this payload.')
    regions = [('zImage and decompressor', *footprint),
               ('initramfs', INITRD_START, INITRD_START + round_up(len(initrd), 4096)),
               ('FDT', FDT_START, FDT_START + round_up(len(fdt), 4096))]
    validate_ranges(regions, [])
    from_receipt = [(row['name'], int(row['start'], 0), int(row['end_exclusive'], 0)) for row in receipt['regions']]
    if regions != from_receipt:
        raise ValueError('RAM plan differs from the regions reconstructed from its payloads.')
    lines = [f'    {{ {start:#x}u, {end:#x}u }},' for _, start, end in regions]
    header = '\n'.join(['static const struct pw4_range planned_regions[] = {', *lines, '};', ''])
    if not stage:
        return header, None
    panel = re.fullmatch(r'[0-9a-f]{64}', receipt.get('panel_waveform_sha256', '')) is not None
    usb_results = receipt.get('usb_results') is True
    file_results = receipt.get('file_results') is True
    storage_only = receipt.get('storage_only') is True
    if file_results and (not panel or usb_results):
        raise ValueError('File results require a panel payload without USB results.')
    if file_results:
        check_file_emmc(paths[-1])
    if storage_only:
        if not file_results:
            raise ValueError('Storage-only test requires file results.')
        check_storage_fdt(paths[-1])
    if panel:
        expected_args = STORAGE_CMDLINE if storage_only else USB_CMDLINE if usb_results else PANEL_CMDLINE
        if (receipt.get('bootargs') != expected_args or
                subprocess.check_output(['fdtget', '-t', 's', paths[-1], '/chosen', 'bootargs'],
                                        text=True).strip() != expected_args):
            raise ValueError('Combined panel test has the wrong RAM boot arguments.')
    elif usb_results:
        raise ValueError('USB results require the combined panel test.')
    check_frontlight_config(build, panel=panel, usb_results=usb_results, file_results=file_results)
    if panel and (not receipt.get('acceptance_marker') or len(initrd) > 5 << 20):
        raise ValueError('The combined panel payload exceeds its initramfs envelope.')
    if not panel and (not receipt.get('frontlight_marker') or len(initrd) > 4096):
        raise ValueError('The staging test requires the small, storage-free frontlight payload.')
    chunks = [(entry, data.ljust(round_up(len(data), 4096), b'\0'))
              for entry, data in zip((KERNEL_START, INITRD_START, FDT_START), (kernel, initrd, fdt))]
    if any(not (start <= entry < entry + len(data) <= end)
           for (_, start, end), (entry, data) in zip(regions, chunks)):
        raise ValueError('A padded payload exceeds its physical reservation.')
    stream = b''.join(data for _, data in chunks)
    if panel and len(stream) // 4096 > 2038:
        raise ValueError('The combined RAM payload exceeds the verified two-page QEMU copy list.')
    digest = ', '.join(f'0x{byte:02x}' for byte in hashlib.sha256(stream).digest())
    header += f'#define RAM_PAYLOAD_BYTES {len(stream)}u\nstatic const u8 ram_payload_sha256[32] = {{ {digest} }};\n'
    if panel:
        offsets = panel_calibration_offsets(paths[-1], fdt)
        for key, offset, sentinel in zip(('VCOM', 'HWID'), offsets, PANEL_CALIBRATION.values()):
            header += f'#define RAM_PANEL_{key}_OFFSET {len(stream) - len(chunks[-1][1]) + offset}u\n'
            header += f'#define RAM_PANEL_{key}_SENTINEL {sentinel:#x}u\n'
    if rehearse:
        lines = [f'    {{ {entry:#x}u, {entry + len(data):#x}u }},' for entry, data in chunks]
        header += '\n'.join(['static const struct pw4_range ram_destinations[] = {', *lines, '};', ''])
    return header, stream


def rehearsal_header(report_path, blob_path, staged_payload, panel=False):
    report = json.loads(report_path.read_text())
    blob = blob_path.read_bytes()
    offset = report['parameters_offset']
    cases = {case['case']: case for case in report['cases']}
    valid = cases.get('valid', {})
    failures = {'premature-end': '0xeb', 'target-outside-regions': '0xe8', 'exhausted-budget': '0xe2',
                'cached-entry': 'cache-on-rejected'}
    if (report['payload_sha256'] != hashlib.sha256(staged_payload).hexdigest()
            or report['transition_sha256'] != hashlib.sha256(blob).hexdigest()
            or not isinstance(offset, int) or offset % 4 or not 0 < offset == len(blob) - 72 <= 4096 - 72
            or any(blob[offset:]) or valid.get('status') != '0xa3' or valid.get('pc') != hex(KERNEL_START)
            or valid.get('r2') != hex(FDT_START) or valid.get('pages_copied') != len(staged_payload) // 4096
            or not valid.get('decompressed_bytes')
            or any(cases.get(name, {}).get('status') != status for name, status in failures.items())):
        raise ValueError('QEMU result, control bytes, and RAM payload do not match.')
    if panel:
        calibrated = cases.get('panel-calibration', {})
        if (calibrated.get('status') != '0xa3' or calibrated.get('pc') != hex(KERNEL_START)
                or calibrated.get('pages_copied') != valid['pages_copied']
                or calibrated.get('decompressed_sha256') != valid['decompressed_sha256']):
            raise ValueError('The combined payload has no passing calibrated FDT rehearsal.')
    rows = ['    ' + ', '.join(f'0x{byte:02x}' for byte in blob[start:start + 12]) + ','
            for start in range(0, len(blob), 12)]
    return '\n'.join(['#define RAM_REHEARSAL 1', f'#define RAM_PARAMETER_OFFSET {offset}u',
                      'static const u8 ram_transition_blob[] = {', *rows, '};', ''])


def check_device_rehearsal(path, staged_payload):
    fields = dict(line.split('=', 1) for line in path.read_text().splitlines() if '=' in line)
    required = {
        'schema': 'readom-pw4-handoff-check-test-v1', 'result': 'handoff_rehearsal_verified',
        'ram_received': str(len(staged_payload)), 'ram_source_pages': str(len(staged_payload) // 4096),
        'ram_verified': '1', 'ram_copy_plan_verified': '1', 'ram_private_table_verified': '1',
        'ram_snapshot_ready': '1', 'ram_table_checks': '255', 'pm_test_restored': '1', 'suspend_result': '-125',
    }
    if any(fields.get(name) != value for name, value in required.items()):
        raise ValueError('The physical rehearsal has not passed for this RAM layout.')


def build_loader(cross, work):
    obj = work / 'module-loader.o'
    elf = work / 'module-loader'
    subprocess.run([cross + 'as', '-march=armv7-a', '-o', obj, HERE / 'module-loader.S'], check=True)
    subprocess.run([cross + 'ld', '-static', '--build-id=none', '-e', '_start', '-o', elf, obj], check=True)
    return elf.read_bytes()


def package_probe(module, loader, staged_payload, output, rehearse=False, boot=False, panel_digest=None,
                  usb_results=False, file_results=False, storage_only=False):
    if (module[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<HH', module, 16) != (1, 40)
            or b'vermagic=4.1.15-lab126 SMP preempt mod_unload modversions ARMv7 p2v8 \0' not in module):
        raise ValueError('Module ELF or ABI does not match the stock PW4 profile.')
    if loader[:6] != b'\x7fELF\x01\x01' or struct.unpack_from('<HH', loader, 16) != (2, 40):
        raise ValueError('Module loader is not an ARM executable.')
    script = (HERE / 'abi-probe.sh.in').read_text()
    for name, payload in [('MODULE', module), ('LOADER', loader)]:
        script = script.replace(f'@{name}_BASE64@', base64.encodebytes(payload).decode('ascii').strip())
        script = script.replace(f'@{name}_SHA256@', hashlib.sha256(payload).hexdigest())
    if staged_payload is None:
        name, kind, result, block = 'Controller', 'controller', 'controller_state_sampled', ''
    else:
        name, kind, result = 'RAM Staging', 'ram-staging', 'ram_staging_verified'
        block = (HERE / 'ram-stage.sh.in').read_text().strip()
        block = block.replace('@RAM_BASE64@', base64.encodebytes(staged_payload).decode('ascii').strip())
        block = block.replace('@RAM_BYTES@', str(len(staged_payload))).replace('@RAM_PAGES@', str(len(staged_payload) // 4096))
    rehearsal = ''
    request = 'printf \'%s\' 1 > "$core_device" || fail core_request_failed'
    boot_report = ''
    if rehearse:
        name, kind, result = 'Handoff Check', 'handoff-check', 'handoff_rehearsal_verified'
        rehearsal = (HERE / 'rehearsal-report.sh.in').read_text().strip()
    if boot:
        name, kind, result = 'RAM Boot', 'ram-boot', 'ram_boot_returned'
        request = (HERE / 'ram-boot-request.sh.in').read_text().strip()
        freeze, thaw = '', ''
        if file_results:
            # 5.15.1.1's busybox has no mount applet (exit 127), so the stock
            # helper resolves a real /bin/mount first. Even if remounting
            # read-only still fails, sync has run and the suspend callback
            # freezes user space: record the skip and keep the jump attempt.
            freeze = ('if remount_user_volume ro; then\n'
                      '    runtime_volume_readonly=1\n'
                      'else\n'
                      '    say "runtime_log_stock_remount_skipped=$?"\n'
                      'fi\n'
                      'say "stock_mount_backend=${stock_mount_backend:-none}"')
            thaw = 'restore_runtime_volume || say runtime_log_stock_thaw_failed'
        request = request.replace('@VOLUME_FREEZE@', freeze).replace('@VOLUME_THAW@', thaw)
        boot_report = (HERE / 'ram-boot-report.sh.in').read_text().strip()
    panel_check = ''
    if panel_digest:
        panel_check = (HERE / 'panel-preflight.sh.in').read_text().strip().replace('@WAVEFORM_SHA@', panel_digest)
    if file_results:
        panel_check += '\n' + (HERE / 'file-log-preflight.sh.in').read_text().strip()
    for marker, value in [('TEST_NAME', name), ('TEST_KIND', kind), ('TEST_RESULT', result), ('RAM_STAGE', block),
                          ('REHEARSAL_REPORT', rehearsal), ('CORE_REQUEST', request), ('BOOT_REPORT', boot_report),
                          ('PANEL_PREFLIGHT', panel_check)]:
        script = script.replace(f'@{marker}@', value)
    if boot:
        script = script.replace('report_dir=/mnt/us/readom-pw4-ram-boot-test', 'report_dir=${READOM_BOOT_REPORT:?}')
        wrapper = (HERE / 'ram-boot-retries.sh.in').read_text()
        if panel_digest:
            name = 'Readom PW4 USB Data Test' if usb_results else 'Readom PW4 Refresh Verify Test'
            directory = 'readom-pw4-usb-data-test' if usb_results else 'readom-pw4-refresh-verify-test'
            if file_results:
                name, directory = 'Readom PW4 Early Boot Log Test', 'readom-pw4-early-boot-test'
            if storage_only:
                name, directory = 'Storage Only - Readom PW4', 'readom-pw4-storage-only-test'
            wrapper = wrapper.replace('Readom PW4 RAM Start Test', name)
            wrapper = wrapper.replace('/mnt/us/readom-pw4-ram-boot-sequence', f'/mnt/us/{directory}')
        script = wrapper.replace('@WORKER@', script.rstrip('\n'))
    with output.open('x') as target:
        target.write(script)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel-source', 'kernel-output', 'ram-payload', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--cross-compile', required=True)
    parser.add_argument('--ram-kernel-output', type=Path, help='kernel build used for the RAM payload if separate from stock')
    parser.add_argument('--stage-payload', action='store_true', help='include the storage-free payload in a RAM staging dry-run')
    parser.add_argument('--rehearse-handoff', type=Path, help='prepare the copy list and private table using a passing QEMU report')
    parser.add_argument('--transition-blob', type=Path, help='the control-page bytes produced alongside the QEMU report')
    boot_mode = parser.add_mutually_exclusive_group()
    boot_mode.add_argument('--boot-ram', type=Path, help='include the one-time RAM boot entry with a passing device rehearsal')
    boot_mode.add_argument('--boot-with-live-check', action='store_true',
                           help='check the combined panel payload and boot in the same stock invocation')
    args = parser.parse_args()
    rehearse = args.rehearse_handoff is not None
    if rehearse != (args.transition_blob is not None):
        parser.error('--rehearse-handoff and --transition-blob must be provided together')
    boot = args.boot_ram is not None or args.boot_with_live_check
    if boot and not rehearse:
        parser.error('booting requires a QEMU rehearsal and its control-page bytes')
    receipt = json.loads((args.ram_payload / 'build-result.json').read_text())
    panel_digest = receipt.get('panel_waveform_sha256')
    if args.boot_with_live_check != bool(panel_digest) or (panel_digest and not re.fullmatch(r'[0-9a-f]{64}', panel_digest)):
        parser.error('--boot-with-live-check must be used with a combined panel payload')
    if args.output.exists():
        parser.exit(1, f'Output already exists: {args.output}\n')
    symvers = args.kernel_output / 'Module.symvers'
    if not symvers.is_file() or '\tmodule_layout\t' not in symvers.read_text():
        parser.exit(1, 'A completed stock kernel build with module CRCs is required.\n')
    crc_symbols = {fields[1] for line in symvers.read_text().splitlines() if len(fields := line.split()) >= 3
                   and fields[0] != '0x00000000' and fields[2] == 'vmlinux'}
    with tempfile.TemporaryDirectory(prefix='pw4-abi-') as workdir:
        work = Path(workdir)
        for name in ('readom_pw4_probe.c', 'handoff-plan.h', 'dma-state.h', 'dma-probe.h'):
            shutil.copyfile(HERE / name, work / name)
        shutil.copyfile(HERE.parent / 'handoff/identity-attrs.h', work / 'identity-attrs.h')
        header, staged_payload = target_plan(args.ram_payload, args.kernel_source,
                                             args.ram_kernel_output or args.kernel_output,
                                             args.cross_compile, args.stage_payload or rehearse, rehearse)
        if rehearse:
            header += rehearsal_header(args.rehearse_handoff, args.transition_blob, staged_payload,
                                       panel=panel_digest is not None)
            for name in ('copy-plan.h', 'ram-rehearsal.h'):
                shutil.copyfile(HERE / name, work / name)
            shutil.copyfile(HERE.parent / 'handoff/transition_abi.h', work / 'transition_abi.h')
        if args.boot_ram is not None:
            check_device_rehearsal(args.boot_ram, staged_payload)
        if boot:
            # The combined path checks RAM, DMA and the private table in the
            # suspend callback immediately before the jump.
            header += '#define RAM_BOOT 1\n'
            shutil.copyfile(HERE / 'ram-boot.h', work / 'ram-boot.h')
            for name in ('cache-ops.S', 'transition.S'):
                shutil.copyfile(HERE.parent / 'handoff' / name, work / name)
        (work / 'target-plan.h').write_text(header)
        makefile = 'obj-m := readom_pw4_probe.o\nccflags-y += -Werror -fno-pic -fno-pie\n'
        if staged_payload is not None:
            (work / 'readom_pw4_probe.c').rename(work / 'probe.c')
            shutil.copyfile(HERE / 'ram-stage.h', work / 'ram-stage.h')
            for name in ('sha256.c', 'sha256.h'):
                shutil.copyfile(HERE.parent / 'handoff' / name, work / name)
            makefile += 'readom_pw4_probe-y := probe.o sha256.o\n'
        if boot:
            makefile += 'readom_pw4_probe-y += cache-ops.o transition.o\nasflags-y += -DPW3_CONTROLLED_HANDOFF\n'
        (work / 'Makefile').write_text(makefile)
        subprocess.run(['make', '-C', args.kernel_source, f'O={args.kernel_output}', f'M={work}',
                        'ARCH=arm', f'CROSS_COMPILE={args.cross_compile}', 'HOSTCC=gcc -fcommon', 'modules'], check=True)
        path = work / 'readom_pw4_probe.ko'
        module = path.read_bytes()
        imports = {line.split()[-1] for line in subprocess.check_output(
            [args.cross_compile + 'nm', '-u', path], text=True).splitlines()}
        missing = (imports | {'module_layout'}) - crc_symbols
        if missing:
            parser.exit(1, f'Missing built-in symbol CRCs: {", ".join(sorted(missing))}\n')
        loader = build_loader(args.cross_compile, work)
    package_probe(module, loader, staged_payload, args.output, rehearse, boot, panel_digest,
                  receipt.get('usb_results') is True, receipt.get('file_results') is True,
                  receipt.get('storage_only') is True)


if __name__ == '__main__':
    main()
