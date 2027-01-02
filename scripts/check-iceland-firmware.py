#!/usr/bin/env python3
"""Check the five embedded OPD2513 A.36 inputs before starting a kernel build."""
import argparse
import hashlib
import os
import runpy
from pathlib import Path

DEVICE = Path(__file__).resolve().parents[1]
TOUCH = 'FW_NT36536_HUAXING.img'
# Full file, including the 0x50-byte header consumed by package/touch/build_touch.py.
TOUCH_SHA256 = '768ffdf8731a3185b4bcca786422f748c235c97d762ca3f92be1d12e3876b20c'


def inputs(stock_root):
    if stock_root is not None:
        gpu = stock_root / 'vendor/firmware'
        touch = stock_root / 'odm/firmware/tp/25926'
    else:
        root = DEVICE.parents[1] / 'inputs'
        gpu = Path(os.environ.get('ICELAND_GPU_FW_DIR', str(root / 'gpu-fw')))
        touch = root / 'touch-fw'
    # Keep the Adreno builder as the single source for the GPU filenames and digests.
    builder = runpy.run_path(str(DEVICE / 'package/build-iceland-adreno840.py'))
    for name, digest in builder['EXPECTED_FIRMWARE'].values():
        yield gpu / name, digest
    yield touch / TOUCH, TOUCH_SHA256


def check(path, expected):
    if not path.is_file():
        return 'missing or not a regular file'
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(65536), b''):
            h.update(block)
    if h.hexdigest() != expected:
        return f'SHA-256 mismatch (got {h.hexdigest()}, expected {expected})'
    return 'OK'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stock-root', type=Path,
                        help='check extracted vendor/ and odm/ directories instead of staged build inputs')
    args = parser.parse_args()
    failed = False
    for path, expected in inputs(args.stock_root):
        try:
            status = check(path, expected)
        except OSError as error:
            status = str(error)
        print(f'{path}: {status}')
        if status != 'OK':
            failed = True
    return int(failed)


if __name__ == '__main__':
    raise SystemExit(main())
