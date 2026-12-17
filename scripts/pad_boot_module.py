# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Pad the ELF boot module to keep GRUB from placing it in the kernel's PT_LOAD gap.

seL4's x86 boot code assumes modules end above the entire kernel, including
holes between PT_LOAD segments. Small modules can fit in such a hole on vb-105;
expanding the initial user ELF at mods_end then overwrites kernel code.
Trailing zero bytes change no ELF load segment or benchmark instruction.
"""
import argparse
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--input', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
parser.add_argument('--minimum-size', type=int, default=16 * 1024 * 1024)
args = parser.parse_args()
assert args.input.resolve() != args.output.resolve()
original = args.input.read_bytes()
assert original.startswith(b'\x7fELF'), 'expected an ELF initialiser module'
with args.output.open('wb') as output:
    output.write(original)
    output.truncate(max(len(original), args.minimum_size))
print(f'Boot module: {len(original)} -> {args.output.stat().st_size} bytes; ELF contents unchanged')
