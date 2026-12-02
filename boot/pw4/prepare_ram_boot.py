#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare the device tree and RAM payload for PW4 Wi-Fi firmware 5.15.1.1."""

import argparse
import gzip
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / 'handoff'))
from derive_kernel_footprint import elf_sections, require

RAM_START = 0x80000000
RAM_END = 0xA0000000
KERNEL_START = RAM_START + 0x8000
INITRD_START = RAM_START + 0x04000000
FDT_START = RAM_START + 0x08000000
CMDLINE = 'console=ttymxc0,115200 rdinit=/init ro'
PANEL_CMDLINE = CMDLINE + ' quiet initcall_debug binder.devices=binder,hwbinder,vndbinder'
STORAGE_CMDLINE = PANEL_CMDLINE + ' cpuidle.off=1'
USB_PRODUCT = 'Readom-PW4-Diagnostics'
USB_CMDLINE = PANEL_CMDLINE + f' g_serial.iProduct={USB_PRODUCT}'
COMPATIBLE = 'amzn,imx6sll-rex fsl,imx6sll'
TEMPLATE_SHA = 'f3da45265567ea3702ef209d0f179d268f8cf1b4b711b4c66cbc3be97425f7d9'
PANEL_CALIBRATION = {'readom,panel-vcom-uv': 0x52565031, 'readom,panel-hwid': 0x52485732}
EMMC_NODE = '/soc/aips-bus@02100000/usdhc@02194000'
WIFI_MMC_NODE = '/soc/aips-bus@02100000/usdhc@02190000'
RNG_NODE = '/soc/aips-bus@02100000/rngb@021b4000'
PXP_NODES = ('/soc/aips-bus@02000000/pxp@020f0000', '/pxp_v4l2_out')
EMMC_COMPATIBLE = ('fsl,imx6sll-usdhc', 'fsl,imx7d-usdhc')
EMMC_VCCQ = '/regulators/sd2_vmmc'
EMMC_VCCQ_HANDLE = 0x52534432
DECOMPRESSOR = {
    'head.S': 'b6908475c95b7258f2fe2a1ea25cacdb5e54e64a256f544453c903264e4a7d14',
    'vmlinux.lds.S': '7b045123996d9dd56d5a88bf121a47688a5f6fa7038f5fdb6ead63ff4d38e1de',
    'Makefile': 'b34e1b6d561fff938eded0f18760e02011a021937ff3e554bea4e52faddf9103',
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def command(*args):
    return subprocess.check_output(args)


def symbols(nm, path):
    found = {}
    for row in command(nm, '-n', path).decode('ascii').splitlines():
        columns = row.split()
        if len(columns) == 3:
            found[columns[2]] = int(columns[0], 16)
    return found


def round_up(value, alignment):
    return (value + alignment - 1) & -alignment


def check_frontlight_config(build, panel=False, usb_results=False, file_results=False):
    config = dict(line.split('=', 1) for line in (build / '.config').read_text().splitlines()
                  if line.startswith('CONFIG_') and '=' in line)
    fragments = ['ram-kernel.config', 'ram-panel-kernel.config'] if panel else ['ram-kernel.config']
    if usb_results:
        fragments.append('ram-panel-usb-kernel.config')
    if file_results:
        fragments.append('ram-panel-file-kernel.config')
    required = {}
    for fragment in fragments:
        for line in (HERE / fragment).read_text().splitlines():
            if line.startswith('CONFIG_'):
                name, value = line.split('=', 1)
                required[name] = value
            elif line.startswith('# CONFIG_'):
                required[line.split()[1]] = 'n'
    for name, value in required.items():
        require(config.get(name, 'n') == value, f'RAM test kernel requires {name}={value}')


def check_module_symbols(path, nm, exported):
    undefined = {symbol for kind, symbol in
                 (line.split() for line in command(nm, '-u', path).decode().splitlines())
                 if kind == 'U'}
    missing = undefined - exported
    require(not missing, f'{path.name} references symbols unavailable in the RAM kernel: '
            + ', '.join(sorted(missing)))


def panel_inputs(directory, source, build, work, cc, nm, usb_results=False, file_results=False,
                 storage_only=False):
    record = dict(line.split('=', 1) for line in (directory / 'report.txt').read_text().splitlines() if '=' in line)
    expected = {'schema': 'readom-pw4-board-data-v1', 'device': 'moonshine-wfo', 'firmware': '5.15.1.1',
                'result': 'board_data_collected', 'fb_name': 'mxc_epdc_fb', 'fb_bits_per_pixel': '8',
                'fb_rotate': '3'}
    if file_results:
        expected.update(fat_partition='/dev/mmcblk1p10', fat_offset='8192', fat_sizelimit='0')
    require(all(record.get(key, '').strip() == value for key, value in expected.items()), 'wrong PW4 panel capture')
    waveform = (directory / 'panel-waveform.fw').read_bytes()
    digest = sha(waveform)
    require(256 <= len(waveform) <= 4 * 1024 * 1024 and record.get('waveform_bytes') == str(len(waveform)) and
            record.get('waveform_sha256') == digest, 'PW4 panel waveform does not match the capture')
    require(waveform[16] == 0x41 and waveform[37] >= 2 and waveform[39] <= 3,
            'PW4 panel capture has an unsupported waveform header')
    exported = {name for _, name, owner, *_ in
                (line.split() for line in (build / 'Module.symvers').read_text().splitlines() if line.strip())
                if owner == 'vmlinux'}
    panel_module = build / 'drivers/video/fbdev/mxc/mxc_epdc_v2_fb.ko'
    check_module_symbols(panel_module, nm, exported)
    module = panel_module.read_bytes()
    release = (build / 'include/config/kernel.release').read_text().strip()
    release_suffix = '-pw4-panel-usb-test' if usb_results else '-pw4-panel-test'
    if file_results:
        release_suffix = '-pw4-panel-file-test'
    require(release.endswith(release_suffix) and module[:6] == b'\x7fELF\x01\x01' and
            struct.unpack_from('<HH', module, 16) == (1, 40) and f'vermagic={release} '.encode() in module and
            b'parm=readom_panel_sha256:' in module, 'PW4 panel module does not match the RAM test kernel')
    (work / 'panel-waveform.fw').write_bytes(waveform)
    (work / 'panel.ko').write_bytes(module)
    flags = ['-DPW4_USB_RESULTS'] if usb_results else []
    if file_results:
        flags.append('-DPW4_FILE_RESULTS')
    if storage_only:
        flags.append('-DPW4_STORAGE_ONLY=1')
    subprocess.run([cc, '-static', '-O2', '-Wall', '-Wextra', '-Werror', '-DBINDER_IPC_32BIT', *flags,
                    f'-DPW4_WAVEFORM_SHA="{digest}"', '-I' + str(source / 'include/uapi/linux/android'),
                    '-I' + str(source / 'drivers/staging/android/uapi'),
                    '-include', source / 'include/uapi/linux/mxcfb.h', HERE / 'ram-panel-init.c',
                    '-o', work / 'init'], check=True)
    for name in ('panel-waveform.fw', 'panel.ko'):
        os.utime(work / name, (0, 0))
    entries = 'dir /proc 0755 0 0\n'
    if not storage_only:
        entries += ('dir /lib 0755 0 0\ndir /lib/firmware 0755 0 0\n'
                    'dir /lib/firmware/imx 0755 0 0\ndir /lib/firmware/imx/epdc 0755 0 0\n'
                    'file /lib/firmware/imx/epdc/readom-panel.fw panel-waveform.fw 0400 0 0\n'
                    'file /mxc_epdc_v2_fb.ko panel.ko 0400 0 0\n')
    if file_results:
        storage_module = build / 'drivers/mmc/host/sdhci-esdhc-imx.ko'
        check_module_symbols(storage_module, nm, exported)
        storage = storage_module.read_bytes()
        require(storage[:6] == b'\x7fELF\x01\x01' and struct.unpack_from('<HH', storage, 16) == (1, 40)
                and f'vermagic={release} '.encode() in storage and b'alias=of:' in storage
                and b'Cfsl,imx7d-usdhc' in storage, 'native MMC module does not match the RAM test kernel')
        (work / 'mmc.ko').write_bytes(storage)
        os.utime(work / 'mmc.ko', (0, 0))
        entries += 'dir /readom-user 0700 0 0\nfile /sdhci-esdhc-imx.ko mmc.ko 0400 0 0\n'
    return entries, digest


def decompressor_footprint(source, build, cross):
    compressed_source = source / 'arch/arm/boot/compressed'
    require(all(sha((compressed_source / name).read_bytes()) == expected
                for name, expected in DECOMPRESSOR.items()), 'PW4 decompressor source changed')
    config = set((build / '.config').read_text().splitlines())
    required = {'CONFIG_KERNEL_LZO=y', 'CONFIG_AUTO_ZRELADDR=y', 'CONFIG_PAGE_OFFSET=0x80000000',
                'CONFIG_OF_FLATTREE=y', 'CONFIG_BLK_DEV_INITRD=y', 'CONFIG_RD_GZIP=y',
                'CONFIG_CMDLINE_FROM_BOOTLOADER=y', 'CONFIG_INITRAMFS_SOURCE=""',
                'CONFIG_ZBOOT_ROM_TEXT=0', 'CONFIG_ZBOOT_ROM_BSS=0'}
    unsupported = {'CONFIG_ARM_APPENDED_DTB=y', 'CONFIG_CPU_BIG_ENDIAN=y',
                   'CONFIG_THUMB2_KERNEL=y', 'CONFIG_ZBOOT_ROM=y', 'CONFIG_XIP_KERNEL=y'}
    require(required <= config and not unsupported & config, 'unsupported PW4 kernel build configuration')

    boot = build / 'arch/arm/boot'
    kernel, raw = (boot / 'zImage').read_bytes(), (boot / 'Image').read_bytes()
    compressed = boot / 'compressed/vmlinux'
    nm = cross + 'nm'
    sym = symbols(nm, compressed)
    output = symbols(nm, build / 'vmlinux')
    sections = elf_sections(compressed)
    stack = sections['.stack']
    stack_end = stack['address'] + stack['bytes']
    require(stack['type'] == 8 and stack['bytes'] == 4096 and stack['address'] >= sym['_end'],
            'unexpected decompressor stack')
    require(all(section['address'] + section['bytes'] <= stack_end
                for section in sections.values() if section['flags'] & 2), 'allocation after decompressor stack')
    require(48 <= len(kernel) <= 8 << 20 and sym['_start'] == sym['_text'] == 0
            and sym['_edata'] == len(kernel)
            and struct.unpack_from('<III', kernel, 0x24) == (0x016F2818, 0, len(kernel)),
            'zImage does not match the compressed ELF')
    # AUTO_ZRELADDR masks the executing PC to a 128 MiB boundary and adds TEXT_OFFSET.
    require(KERNEL_START & 0xF8000000 == RAM_START and output['_text'] == KERNEL_START
            and KERNEL_START <= output['_stext'] < KERNEL_START + len(raw)
            and output['swapper_pg_dir'] == (KERNEL_START - 16384) & -16384,
            'unexpected kernel link or physical entry address')
    require(0 <= sym['input_data'] < sym['input_data_end'] - 4 <= len(kernel) - 4,
            'compressed data exceeds zImage bounds')
    payload = kernel[sym['input_data']:sym['input_data_end']]
    require(struct.unpack_from('<I', payload, len(payload) - 4)[0] == len(raw), 'LZO size trailer differs')
    require(subprocess.check_output(['lzop', '-dc'], input=payload[:-4]) == raw,
            'actual LZO content does not match the built Image')

    # The two paths through the pinned restart/relocation instructions share this envelope.
    copy_start = sym['restart'] & -32
    relocated = (KERNEL_START + len(raw) + ((sym['reloc_code_end'] - sym['restart'] + 256) & -256)) & -256
    relocated_delta = relocated - (KERNEL_START + copy_start)
    footprint_end = max(output['_end'], KERNEL_START + stack_end + 65536,
                        relocated + round_up(sym['_edata'] - copy_start, 32),
                        KERNEL_START + stack_end + relocated_delta + 65536)
    require(KERNEL_START < output['_end'] <= footprint_end, 'invalid decompressed kernel/BSS extent')
    return kernel, (RAM_START, round_up(footprint_end, 4096))


def fdt_cells(path, node, name):
    return tuple(int(cell, 16) for cell in command('fdtget', '-t', 'x', path, node, name).split())


def validate_ranges(regions, reserved):
    for index, (name, start, end) in enumerate(regions):
        require(RAM_START <= start < end <= RAM_END, f'{name} lies outside PW4 RAM')
        require(not (start & 4095 or end & 4095), f'{name} is not page aligned')
        for other, first, limit in regions[:index] + reserved:
            require(end <= first or start >= limit, f'{name} overlaps {other}')


def check_file_emmc(path):
    properties = command('fdtget', '-p', path, EMMC_NODE).decode().splitlines()
    require(command('fdtget', '-t', 's', path, EMMC_NODE, 'compatible').decode().split() == list(EMMC_COMPATIBLE)
            and command('fdtget', '-t', 's', path, '/aliases', 'mmc1').decode().strip() == EMMC_NODE
            and command('fdtget', '-t', 's', path, EMMC_NODE, 'status').strip() == b'okay'
            and fdt_cells(path, EMMC_NODE, 'reg') == (0x02194000, 0x4000)
            and fdt_cells(path, EMMC_NODE, 'bus-width') == (8,)
            and 'non-removable' in properties
            and command('fdtget', '-t', 's', path, WIFI_MMC_NODE, 'status').strip() == b'disabled'
            and fdt_cells(path, EMMC_NODE, 'vqmmc-supply') == (EMMC_VCCQ_HANDLE,)
            and fdt_cells(path, EMMC_VCCQ, 'phandle') == (EMMC_VCCQ_HANDLE,)
            and all(fdt_cells(path, EMMC_VCCQ, name) == (1800000,)
                    for name in ('regulator-min-microvolt', 'regulator-max-microvolt')),
            'file logging requires the native PW4 eMMC controller and fixed 1.8 V I/O supply')
    require(command('fdtget', '-t', 's', path, RNG_NODE, 'status').strip() == b'disabled',
            'file logging cannot wait on the legacy hardware RNG interrupt')


def check_storage_fdt(path):
    for node in PXP_NODES:
        require(command('fdtget', '-t', 's', path, node, 'status').strip() == b'disabled',
                f'storage-only test requires {node} to be disabled')


def prepare_fdt(template, output, initrd_end, footprint, bootargs, panel=False, usb_results=False,
                file_results=False, storage_only=False):
    require(sha(template.read_bytes()) == TEMPLATE_SHA, 'expected the pinned PW4 Wi-Fi device tree')
    shutil.copyfile(template, output)
    require(command('fdtget', '-t', 's', output, '/', 'compatible').decode().strip() == COMPATIBLE,
            'unexpected DTB compatible strings')
    root_nodes = command('fdtget', '-l', output, '/').decode().splitlines()
    require('mwan' not in root_nodes and 'idme' not in root_nodes, 'unexpected cellular or device identity node')
    require(fdt_cells(output, '/', '#address-cells') == (1,) and fdt_cells(output, '/', '#size-cells') == (1,),
            'unexpected FDT address format')
    memory_properties = command('fdtget', '-p', output, '/memory').decode().splitlines()
    require(command('fdtget', '-t', 's', output, '/memory', 'device_type').strip() == b'memory'
            and 'linux,usable-memory' not in memory_properties, 'unexpected Linux memory node')
    require(fdt_cells(output, '/memory', 'reg') == (RAM_START, 0x80000000), 'template memory range changed')
    if 'chosen' not in root_nodes:
        subprocess.run(['fdtput', '-c', output, '/chosen'], check=True)
    if panel:
        for name, sentinel in PANEL_CALIBRATION.items():
            subprocess.run(['fdtput', '-t', 'x', output, '/chosen', name, f'{sentinel:x}'], check=True)
    if file_results:
        require(command('fdtget', '-t', 's', output, EMMC_NODE, 'compatible').strip() == b'falcon_blk'
                and command('fdtget', '-t', 's', output, EMMC_VCCQ, 'regulator-name').strip() == b'eMMC_VCCQ'
                and struct.pack('>I', EMMC_VCCQ_HANDLE) not in output.read_bytes(),
                'unexpected stock PW4 eMMC wiring')
        # Falcon owns USDHC2 in the stock tree. Restore the SoC's original
        # native bindings in the RAM tree and describe the fixed I/O rail.
        subprocess.run(['fdtput', '-t', 's', output, EMMC_NODE, 'compatible', *EMMC_COMPATIBLE], check=True)
        subprocess.run(['fdtput', '-t', 's', output, WIFI_MMC_NODE, 'status', 'disabled'], check=True)
        # The stock RNG driver's self-test waits indefinitely for its IRQ.
        # The RAM boot logger does not consume hardware random numbers.
        subprocess.run(['fdtput', '-t', 's', output, RNG_NODE, 'status', 'disabled'], check=True)
        subprocess.run(['fdtput', '-d', output, EMMC_NODE, 'no-removable', 'nofalcon'], check=True)
        subprocess.run(['fdtput', output, EMMC_NODE, 'non-removable'], check=True)
        subprocess.run(['fdtput', '-t', 'x', output, EMMC_VCCQ, 'phandle', f'{EMMC_VCCQ_HANDLE:x}'], check=True)
        subprocess.run(['fdtput', '-t', 'x', output, EMMC_NODE, 'vqmmc-supply', f'{EMMC_VCCQ_HANDLE:x}'], check=True)
        check_file_emmc(output)
    if storage_only:
        for node in PXP_NODES:
            subprocess.run(['fdtput', '-t', 's', output, node, 'status', 'disabled'], check=True)
        check_storage_fdt(output)
    if usb_results:
        otg = '/soc/aips-bus@02100000/usb@02184000'
        i2c = '/soc/aips-bus@02100000/i2c@021a8000'
        detector = f'{i2c}/max14656@35'
        require(command('fdtget', '-t', 's', output, otg, 'dr_mode').strip() == b'peripheral' and
                command('fdtget', '-t', 's', output, otg, 'status').strip() == b'okay' and
                command('fdtget', '-t', 's', output, '/soc/aips-bus@02100000/usb@02184200', 'status').strip() == b'disabled',
                'unexpected PW4 USB device-only wiring')
        require(command('fdtget', '-t', 's', output, i2c, 'status').strip() == b'okay' and
                command('fdtget', '-t', 's', output, detector, 'compatible').strip() == b'maxim,max14656' and
                fdt_cells(output, detector, 'reg') == (0x35,), 'unexpected PW4 USB detector wiring')
    for node, name, values in [('/memory', 'reg', (RAM_START, RAM_END - RAM_START)),
                               ('/chosen', 'linux,initrd-start', (INITRD_START,)),
                               ('/chosen', 'linux,initrd-end', (initrd_end,))]:
        subprocess.run(['fdtput', '-t', 'x', output, node, name, *(f'{value:x}' for value in values)], check=True)
        require(fdt_cells(output, node, name) == values, f'FDT property did not round trip: {name}')
    subprocess.run(['fdtput', '-t', 's', output, '/chosen', 'bootargs', bootargs], check=True)
    require(command('fdtget', '-t', 's', output, '/chosen', 'bootargs').decode().strip() == bootargs,
            'FDT bootargs did not round trip')
    data = output.read_bytes()
    require(40 <= len(data) <= 65536 and struct.unpack_from('>II', data) == (0xD00DFEED, len(data)),
            'DTB header or size differs from the emitted tree')
    reserved = []
    structure_offset, _, reservation_offset = struct.unpack_from('>III', data, 8)
    for offset in range(reservation_offset, structure_offset - 15, 16):
        start, size = struct.unpack_from('>QQ', data, offset)
        if start == size == 0:
            break
        require(size > 0, 'invalid FDT memory reservation')
        reserved.append(('FDT memory reservation', start, start + size))
    else:
        raise RuntimeError('unterminated FDT memory reservation table')
    for node in command('fdtget', '-l', output, '/reserved-memory').decode().splitlines():
        cells = fdt_cells(output, f'/reserved-memory/{node}', 'reg')
        require(cells and len(cells) % 2 == 0, f'invalid reservation: {node}')
        reserved.extend((node, start, start + size) for start, size in zip(cells[::2], cells[1::2]))
    regions = [('zImage and decompressor', *footprint),
               ('initramfs', INITRD_START, round_up(initrd_end, 4096)),
               ('FDT', FDT_START, FDT_START + round_up(len(data), 4096))]
    validate_ranges(regions, reserved)
    return regions


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel-source', 'kernel-output', 'template', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--cross-compile', required=True)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument('--frontlight', action='store_true', help='require the storage-free RAM config and signal on the frontlight')
    modes.add_argument('--panel-data', type=Path, help='stock panel capture for the combined display/IPC/frontlight RAM test')
    result_modes = parser.add_mutually_exclusive_group()
    result_modes.add_argument('--usb-results', action='store_true', help='also send the panel result over CDC ACM')
    result_modes.add_argument('--file-results', action='store_true', help='save RAM diagnostics to the verified PW4 user volume')
    parser.add_argument('--storage-only', action='store_true', help='test the RAM log without PXP, display or IPC')
    parser.add_argument('--user-cc', default='arm-linux-gnueabi-gcc')
    args = parser.parse_args()
    if (args.usb_results or args.file_results) and not args.panel_data:
        parser.error('a result destination requires --panel-data')
    if args.storage_only and not args.file_results:
        parser.error('--storage-only requires --file-results')
    bootargs = USB_CMDLINE if args.usb_results else PANEL_CMDLINE if args.panel_data else CMDLINE
    if args.storage_only:
        bootargs = STORAGE_CMDLINE
    require(not args.output.exists(), f'output already exists: {args.output}')
    if args.frontlight or args.panel_data:
        check_frontlight_config(args.kernel_output, panel=args.panel_data is not None, usb_results=args.usb_results,
                                file_results=args.file_results)
    kernel, footprint = decompressor_footprint(args.kernel_source, args.kernel_output, args.cross_compile)
    with tempfile.TemporaryDirectory(prefix='.pw4-build-', dir=args.output.parent) as workdir:
        work = Path(workdir)
        init = work / 'init'
        init_sources = [HERE / 'ram-init.S']
        if args.frontlight:
            init_sources.extend(['-DPW4_FRONTLIGHT', HERE / 'ram-frontlight.c'])
        if args.panel_data:
            panel_entries, panel_digest = panel_inputs(args.panel_data, args.kernel_source.resolve(),
                                                        args.kernel_output, work, args.user_cc,
                                                        args.cross_compile + 'nm', args.usb_results,
                                                        args.file_results, args.storage_only)
        else:
            subprocess.run([args.cross_compile + 'gcc', '-nostdlib', '-static', '-march=armv7-a',
                            '-marm', '-Os', '-ffreestanding', '-fomit-frame-pointer', '-fno-stack-protector',
                            '-Wall', '-Wextra', '-Werror',
                            '-Wl,--build-id=none,-e,_start', '-o', init, *init_sources], check=True)
        # gen_init_cpio takes regular files' timestamps from stat, even with -t.
        os.utime(init, (0, 0))
        cpio_list = work / 'cpio.list'
        entries = 'dir /dev 0755 0 0\nnod /dev/console 0600 0 0 c 5 1\nfile /init init 0755 0 0\n'
        if args.frontlight or args.panel_data:
            entries += 'dir /sys 0755 0 0\n'
        if args.panel_data:
            entries += panel_entries
        cpio_list.write_text(entries)
        archive = subprocess.check_output([args.kernel_output.resolve() / 'usr/gen_init_cpio', '-t', '0', cpio_list.name],
                                          cwd=work)
        ramdisk = gzip.compress(archive, mtime=0)
        stage = work / 'stage'
        stage.mkdir()
        regions = prepare_fdt(args.template, stage / 'test.dtb', INITRD_START + len(ramdisk), footprint, bootargs,
                              panel=args.panel_data is not None, usb_results=args.usb_results,
                              file_results=args.file_results, storage_only=args.storage_only)
        (stage / 'zImage').write_bytes(kernel)
        (stage / 'initramfs.cpio.gz').write_bytes(ramdisk)
        receipt = {
            'model': 'PW4 Wi-Fi (Moonshine WFO)', 'stock_firmware': '5.15.1.1',
            'entry': hex(KERNEL_START), 'r2_fdt': hex(FDT_START),
            'bootargs': bootargs,
            'regions': [{'name': name, 'start': hex(start), 'end_exclusive': hex(end)} for name, start, end in regions],
            'sha256': {path.name: sha(path.read_bytes()) for path in sorted(stage.iterdir())},
            'physical_jump_verified': False,
        }
        if args.frontlight:
            receipt['frontlight_marker'] = 'ti-lm3695 on bl, two 64/512 cycles, then restore original brightness'
        if args.panel_data:
            receipt['panel_waveform_sha256'] = panel_digest
            receipt['userspace_marker'] = 'one bright pulse, a low level, then restore original brightness'
            receipt['acceptance_marker'] = 'four gray bars with a controller completion record and two long frontlight pulses'
        if args.usb_results:
            receipt['usb_results'] = True
        if args.file_results:
            receipt['file_results'] = True
        if args.storage_only:
            receipt['storage_only'] = True
            receipt['userspace_marker'] = 'READOM PW4 PANEL INIT on the console'
            receipt['acceptance_marker'] = 'a synced RAM log containing PASS stage=storage_complete'
        (stage / 'build-result.json').write_text(json.dumps(receipt, indent=2) + '\n')
        stage.rename(args.output)
    print(json.dumps(receipt, indent=2))


if __name__ == '__main__':
    try:
        main()
    except (RuntimeError, OSError, KeyError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
