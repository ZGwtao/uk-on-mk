# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Fresh, independent PDs boot sequentially by priority on one CPU."""
import argparse
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument('--count', type=int, required=True)
p.add_argument('--cpu', type=int, default=2)
p.add_argument('--controller-cpu', type=int, default=4)
p.add_argument('--output', type=Path, required=True)
a = p.parse_args()
assert 1 <= a.count <= 100
parts = ['<?xml version="1.0" encoding="UTF-8"?><system>',
         '<memory_region name="tsc" prefill_bootinfo="x86_tsc_freq" />']
for i in range(a.count):
    parts += [f'<memory_region name="heap{i}" size="0x800000" page_size="0x200000" />',
              f'<memory_region name="report{i}" size="0x1000" />',
              f'<protection_domain name="boot{i}" priority="{200-i}" cpu="{a.cpu}" '
              'budget="100000" period="100000" stack_size="0x10000">',
              '<program_image path="receiver.elf" />',
              f'<map mr="heap{i}" vaddr="0x200000000" perms="rw" '
              'setvar_vaddr="carrels_heap_base" setvar_size="carrels_heap_size" />',
              f'<map mr="report{i}" vaddr="0x60000000" perms="rw" />',
              '<map mr="tsc" vaddr="0x70000000" perms="r" setvar_vaddr="carrels_tsc_info" />',
              '</protection_domain>']
parts += [f'<protection_domain name="controller" priority="254" cpu="{a.controller_cpu}" stack_size="0x10000">',
          '<program_image path="controller.elf" />',
          '<map mr="tsc" vaddr="0x70000000" perms="r" setvar_vaddr="boot_tsc_info" />',
          '<ioport id="0" addr="0x3f8" size="8" />']
for i in range(a.count):
    parts += [f'<map mr="report{i}" vaddr="{hex(0x60000000+i*4096)}" perms="r" />']
parts += ['</protection_domain></system>']
a.output.write_text('\n'.join(parts)+'\n')
