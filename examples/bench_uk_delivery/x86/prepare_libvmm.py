# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Load the unmodified KVM guest ELF into a flat image and export boot symbols."""
import argparse
from pathlib import Path
import struct
import subprocess
p = argparse.ArgumentParser()
p.add_argument('elf', type=Path)
p.add_argument('--image', type=Path, required=True)
p.add_argument('--header', type=Path, required=True)
a = p.parse_args()
data = a.elf.read_bytes()
assert data[:6] == b'\x7fELF\x02\x01'
phoff = struct.unpack_from('<Q', data, 32)[0]
phsize, count = struct.unpack_from('<HH', data, 54)
segments = [struct.unpack_from('<IIQQQQQQ', data, phoff+i*phsize) for i in range(count)]
segments = [s for s in segments if s[0] == 1 and s[6]]
base = 0x100000
end = max(s[4]+s[6] for s in segments)
assert min(s[4] for s in segments) == base and end < 0x8000000
image = bytearray(end-base)
for _, _, offset, _, address, size, _, _ in segments:
    image[address-base:address-base+size] = data[offset:offset+size]
a.image.write_bytes(image)
symbols = {}
for line in subprocess.check_output(['nm', '-an', str(a.elf)], text=True).splitlines():
    parts = line.split()
    if len(parts) == 3:
        symbols[parts[2]] = int(parts[0], 16)
needed = ['lcpu_start64', 'x86_bpt_pml4', 'gdt64', 'gdt64_end', 'multiboot_entry',
          'uk_plat_native_sarg', 'uk_plat_native_sstackp', 'uk_plat_native_sentry', 'multiboot_bootstack']
a.header.write_text('#pragma once\n'+''.join(f'#define GUEST_{name.upper()} 0x{symbols[name]:x}UL\n' for name in needed))
