# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

import argparse
import selectors
import subprocess
import time
from pathlib import Path

parser = argparse.ArgumentParser(description='Validate x86 seL4 preemptive PD delivery on QEMU.')
parser.add_argument('--sdk', type=Path, required=True)
parser.add_argument('--config', default='smp-debug')
parser.add_argument('--kernel', type=Path)
parser.add_argument('--image', type=Path)
parser.add_argument('--receiver-cpu', type=int, default=0)
parser.add_argument('--source-cpu', type=int, default=1)
parser.add_argument('--log', type=Path, required=True)
parser.add_argument('--cpus', type=int, default=12)
parser.add_argument('--timeout', type=float, default=90)
args = parser.parse_args()
example = Path(__file__).resolve().parent
image = args.image or example / 'build' / args.config / f'cpu{args.receiver_cpu}-{args.source_cpu}' / 'loader.img'
if not image.is_file():
    parser.error(f'missing image: {image}')
kernel = args.kernel or args.sdk.resolve() / 'board/x86_64_generic' / args.config / 'elf/sel4_32.elf'
command = ['qemu-system-x86_64', '-machine', 'q35', '-cpu',
           'qemu64,+fsgsbase,+pdpe1gb,+pcid,+invpcid,+xsave,+xsaves,+xsaveopt',
           '-m', '2G', '-smp', str(max(args.cpus, args.receiver_cpu + 1, args.source_cpu + 1)),
           '-nographic', '-serial', 'mon:stdio', '-kernel', str(kernel), '-initrd', str(image)]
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
print(f'pd-x86: {"PASS" if passed else "FAIL"} ({args.log})')
raise SystemExit(0 if passed else 1)
