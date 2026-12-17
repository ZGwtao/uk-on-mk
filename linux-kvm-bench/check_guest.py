# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""TCG checks guest long mode, APIC, IDT, IRQ frame and common handler only."""
import subprocess
from pathlib import Path

command = [
    'qemu-system-x86_64', '-machine', 'pc,accel=tcg', '-cpu', 'max',
    '-m', '128M', '-smp', '1', '-display', 'none', '-serial', 'none',
    '-monitor', 'none', '-no-reboot', '-no-shutdown',
    '-kernel', 'qemu-test-32.elf', '-debugcon', 'stdio',
    '-device', 'isa-debug-exit,iobase=0xf4,iosize=0x04',
]
try:
    result = subprocess.run(command, capture_output=True, timeout=30)
except subprocess.TimeoutExpired as error:
    Path('qemu-test.log').write_bytes((error.stdout or b'') + (error.stderr or b''))
    raise SystemExit('TCG guest self-test timed out; inspect qemu-test.log')
output = result.stdout + result.stderr
Path('qemu-test.log').write_bytes(output)
print(output.decode(errors='replace'), end='')
assert result.returncode == 33, f'unexpected QEMU status {result.returncode}'
assert b'KVM-GUEST|PASS: 512 architectural self-IPI deliveries' in output
