#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare a separate PW4 kernel tree with Android 8.1 Binder and optional EPDC sources."""

import argparse
import base64
import hashlib
from pathlib import Path
import shutil
import tarfile
import tempfile
from urllib.request import urlopen


UPSTREAM = '55cecca35d111ea993d3475d891f70dbb9137a63'  # ASB-2021-10-05_4.4-o-mr1
GITILES = 'https://android.googlesource.com/kernel/common/+/'
DRIVERS = 'drivers/android/'
UAPI = 'include/uapi/linux/android/binder.h'
DISPLAY = 'drivers/video/fbdev/mxc/'
DISPLAY_VENDOR_MAKEFILE = 'b0de4641f9fe7ce26c060733a8c118912810a68ed664aa740c706aafedcaac80'
VENDOR_SHA256 = {
    DRIVERS + 'Kconfig': '2e92b1dc5e3dc9f8822488cb4479891932eb419f9ce97d2a81167f361e74f795',
    DRIVERS + 'Makefile': '8c99bfac86de52668314853eadeadd43ba2132f51cdca3061a519c9363b6b3be',
    DRIVERS + 'binder.c': '7be86e51cddcb2af6248de3bdbd96b256d7070c72a5a4a4e45f52e0e46905a8e',
    DRIVERS + 'binder_trace.h': '0746eb130666275f205d67de4abe513947f531d178205ef31894a5b0a5af0db4',
    UAPI: '4e1fd815c026c47a227274bb70e5ec4c8a11f1b812e97aa1f1f607c932d1f021',
}
UPSTREAM_SHA256 = {
    DRIVERS + 'Kconfig': 'a2e7866c52a05dfbbfff3262e5746e3e6b91599153cbe83680082c74da221364',
    DRIVERS + 'Makefile': 'f883a3a949ae852ab8a26b3db87e588ddf24c3b2a071a52e9a642cca8a304d80',
    DRIVERS + 'binder.c': 'd1ea36cf7cd8adc4412f607e029ea0a6a64a8586011bba894222442e0bb9505f',
    DRIVERS + 'binder_alloc.c': 'c97752e7a941679c967eb77e181125d99d8714d27b865249d843cc71433a5969',
    DRIVERS + 'binder_alloc.h': '0f3bfbc567c29b22949a2bc2b05f8749ca46070764b98fbb7ca27fd5e253fe4f',
    DRIVERS + 'binder_alloc_selftest.c': '973872ff57a8d1d32b874b5a4abccd1f4ab799f132eb2dcb55440bb07d75ba39',
    DRIVERS + 'binder_trace.h': '06c99391207e5e415c885afcc4f0d3adfa9fde99cf23f7e837573fbabfcd4b83',
    UAPI: 'edd10efa7881381aaa6b8a9faf0e289ffdb4e2e2e9d26d0516a81aa65b60a17a',
}

# From Kindle_src_5.18.1.1.1_4769680023.tar.gz for Paperwhite (10th Generation).
DISPLAY_SHA256 = {
    DISPLAY + 'Makefile': '1a2356e5a99958f6e49a64c23876b991e53006e06fd4aa70d801ee880e729104',
    DISPLAY + 'mxc_epdc_fb_lab126.c': 'c158a298a8539ffc4c7d3438bb0176b4364f1ba67a1aa6aa9908e6b284392fa0',
    DISPLAY + 'neon/Makefile': '817b88d28db351005d31e9b5d42a849c383bb98298fce214050e211bc01394fb',
    DISPLAY + 'neon/neon_ops.c': '7cd73ae6543a6815c9e328ee30f2afb5ff8b89026c55b3b0c1a7071e8054ba49',
}


def upstream_files(cache):
    files = {}
    for name, digest in UPSTREAM_SHA256.items():
        if cache is not None:
            contents = (cache / name).read_bytes()
        else:
            with urlopen(f'{GITILES}{UPSTREAM}/{name}?format=TEXT', timeout=30) as response:
                contents = base64.b64decode(response.read())
        if hashlib.sha256(contents).hexdigest() != digest:
            raise ValueError(f'Unexpected Android Common Binder source for {name}')
        files[name] = contents
    return files


def display_files(archive):
    files = {}
    with tarfile.open(archive, mode='r|gz') as release:
        kernel = next((member for member in release if member.name == 'gplrelease/linux-4.1.15.tar.gz'), None)
        if kernel is None or not kernel.isfile():
            raise ValueError('Missing PW4 kernel archive in the selected display source release')
        with tarfile.open(fileobj=release.extractfile(kernel), mode='r|gz') as sources:
            for member in sources:
                digest = DISPLAY_SHA256.get(member.name)
                if digest is None:
                    continue
                if not member.isfile() or member.name in files or member.size > 128 * 1024:
                    raise ValueError(f'Unexpected PW4 display archive member {member.name}')
                contents = sources.extractfile(member).read()
                if hashlib.sha256(contents).hexdigest() != digest:
                    raise ValueError(f'Unexpected PW4 display source for {member.name}')
                files[member.name] = contents
    if files.keys() != DISPLAY_SHA256.keys():
        raise ValueError('Missing source files in the selected PW4 display release')
    return files


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel-source', required=True, type=Path)
    parser.add_argument('--upstream-cache', type=Path, help='reuse a local copy of the pinned source files')
    parser.add_argument('--display-source-archive', type=Path,
                        help='also recover the published PW4 EPDC sources from Kindle 5.18.1.1.1')
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    source, output = args.kernel_source.resolve(), args.output.resolve()
    if output.exists() or source in output.parents:
        raise ValueError('Choose a new output directory outside the vendor source tree.')
    vendor = dict(VENDOR_SHA256)
    if args.display_source_archive is not None:
        vendor[DISPLAY + 'Makefile'] = DISPLAY_VENDOR_MAKEFILE
    for name, digest in vendor.items():
        path = source / name
        if path.resolve() != path or hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError(f'Unexpected PW4 5.15.1.1 source for {name}')
    files = upstream_files(args.upstream_cache)
    if args.display_source_archive is not None:
        files.update(display_files(args.display_source_archive))
    with tempfile.TemporaryDirectory(prefix='.pw4-binder-', dir=output.parent) as work:
        staged = Path(work) / 'linux'
        shutil.copytree(source, staged, symlinks=True)
        for name, contents in files.items():
            path = staged / name
            if path.resolve() != path:
                raise ValueError(f'Unexpected symlink for kernel source {name}')
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(contents)
        staged.rename(output)
    print(f'Prepared PW4 Binder from Android Common {UPSTREAM}')
    if args.display_source_archive is not None:
        print('Recovered pinned PW4 EPDC sources from Kindle 5.18.1.1.1')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, tarfile.TarError) as error:
        raise SystemExit(str(error))
