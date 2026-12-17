# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
import argparse
import selectors
import subprocess
import time
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument('--backend', choices=['pd', 'kvm'], required=True)
p.add_argument('--sdk', type=Path, required=True)
p.add_argument('--log', type=Path, required=True)
p.add_argument('--image', type=Path)
p.add_argument('--timeout', type=float, default=90)
a = p.parse_args()
base = Path(__file__).resolve().parent.parent/'build/x86_64_generic/smp-debug'/a.backend
command = ['qemu-system-x86_64', '-machine', 'q35', '-cpu',
           'qemu64,+fsgsbase,+pdpe1gb,+pcid,+invpcid,+xsave,+xsaves,+xsaveopt,+x2apic',
           '-m', '2G', '-smp', '6', '-nographic', '-serial', 'mon:stdio']
if a.backend == 'pd':
    command += ['-kernel', str(a.sdk.resolve()/'board/x86_64_generic/smp-debug/elf/sel4_32.elf'),
                '-initrd', str(a.image or base/'loader-padded.img')]
    success = b'DELIVERY|PASS: all sequences, payloads and resumptions verified'
else:
    command += ['-kernel', str(a.image or base/'guest-32.elf'), '-debugcon', 'file:/tmp/uk-x86-debugcon.log',
                '-global', 'isa-debugcon.iobase=0xe9']
    success = b'UKX86|PASS:'
if a.backend == 'kvm':
    Path('/tmp/uk-x86-debugcon.log').unlink(missing_ok=True)
process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
output = bytearray()
passed = False
deadline = time.monotonic()+a.timeout
with a.log.open('wb') as stream:
    try:
        with selectors.DefaultSelector() as selector:
            selector.register(process.stdout, selectors.EVENT_READ)
            while time.monotonic() < deadline:
                if a.backend == 'kvm':
                    debug = Path('/tmp/uk-x86-debugcon.log')
                    if debug.exists() and success in debug.read_bytes():
                        passed = True
                        break
                if not selector.select(timeout=.25):
                    continue
                chunk = process.stdout.read1(65536)
                if not chunk:
                    break
                stream.write(chunk)
                stream.flush()
                output.extend(chunk)
                if success in output:
                    passed = True
                    break
                if b'BENCH_DIAGNOSTIC_END' in output or b'MON|ERROR:' in output:
                    break
    finally:
        process.terminate()
        try:
            remaining, _ = process.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            remaining, _ = process.communicate()
        stream.write(remaining)
        if a.backend == 'kvm' and Path('/tmp/uk-x86-debugcon.log').exists():
            stream.write(Path('/tmp/uk-x86-debugcon.log').read_bytes())
print(a.backend, 'PASS' if passed else 'FAIL', a.log)
raise SystemExit(0 if passed else 1)
