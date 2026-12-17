# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

import argparse
import selectors
import subprocess
import time
from pathlib import Path

parser = argparse.ArgumentParser(description='Validate one delivery backend on AArch64 QEMU.')
parser.add_argument('--backend', choices=['pd', 'vm', 'lr'], required=True)
parser.add_argument('--log', type=Path, required=True)
parser.add_argument('--image', type=Path)
parser.add_argument('--timeout', type=float, default=90)
args = parser.parse_args()
image = args.image or (
    Path(__file__).resolve().parent / 'build/qemu_virt_aarch64/smp-debug' / args.backend / 'loader.img'
)
if not image.is_file():
    parser.error(f'missing image: {image}')
command = ['qemu-system-aarch64', '-machine', 'virt,virtualization=on', '-cpu', 'cortex-a53',
           '-m', '2G', '-smp', '4', '-nographic', '-serial', 'mon:stdio',
           '-device', f'loader,file={image},addr=0x70000000,cpu-num=0']
output = bytearray()
passed = False
deadline = time.monotonic() + args.timeout
args.log.parent.mkdir(parents=True, exist_ok=True)
with args.log.open('wb') as log:
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT)
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(process.stdout, selectors.EVENT_READ)
            while time.monotonic() < deadline:
                if not selector.select(timeout=1):
                    continue
                chunk = process.stdout.read1(65536)
                if not chunk:
                    break
                log.write(chunk)
                log.flush()
                output.extend(chunk)
                if b'DELIVERY|FAIL:' in output or b'MON|ERROR:' in output:
                    break
                if b'DELIVERY|PASS: all sequences, payloads and resumptions verified' in output:
                    passed = True
                    break
    finally:
        process.terminate()
        try:
            remaining, _ = process.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            remaining, _ = process.communicate()
        log.write(remaining)
print(f'{args.backend}: {"PASS" if passed else "FAIL"} ({args.log})')
raise SystemExit(0 if passed else 1)
