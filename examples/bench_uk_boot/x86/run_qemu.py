# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
import argparse
import selectors
import subprocess
import time
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument('--backend', choices=['pd', 'kvm'], required=True)
p.add_argument('--image', type=Path, required=True)
p.add_argument('--sdk', type=Path, required=True)
p.add_argument('--log', type=Path, required=True)
a = p.parse_args()
debug = a.log.with_suffix('.debugcon')
debug.unlink(missing_ok=True)
command = ['qemu-system-x86_64', '-machine', 'q35', '-cpu',
           'qemu64,+fsgsbase,+pdpe1gb,+pcid,+invpcid,+xsave,+xsaves,+xsaveopt,+x2apic,+rdrand',
           '-m', '2G', '-smp', '6', '-nographic', '-serial', 'mon:stdio']
if a.backend == 'pd':
    command += ['-kernel', str(a.sdk/'board/x86_64_generic/smp-debug/elf/sel4_32.elf'), '-initrd', str(a.image)]
else:
    command += ['-kernel', str(a.image), '-debugcon', 'file:'+str(debug),
                '-global', 'isa-debugcon.iobase=0xe9', '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04']
process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
output = bytearray()
passed = False
try:
    with a.log.open('wb') as stream, selectors.DefaultSelector() as selector:
        selector.register(process.stdout, selectors.EVENT_READ)
        deadline = time.monotonic()+120
        while time.monotonic() < deadline:
            if debug.exists() and b'BOOTQEMU|PASS' in debug.read_bytes():
                passed = True
                break
            if selector.select(timeout=.25):
                chunk = process.stdout.read1(65536)
                if not chunk:
                    if debug.exists() and b'BOOTQEMU|PASS' in debug.read_bytes(): passed = True
                    break
                stream.write(chunk)
                stream.flush()
                output.extend(chunk)
                if b'BOOT|PASS: fresh images reached main and allocator/RAMFS checks passed' in output:
                    passed = True
                    break
finally:
    process.terminate()
    try: process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
assert passed, a.log
print('PASS:', a.backend, a.log)
