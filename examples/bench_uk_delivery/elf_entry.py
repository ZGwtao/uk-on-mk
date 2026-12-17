# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
import sys
from pathlib import Path
from elftools.elf.elffile import ELFFile
with open(sys.argv[1], 'rb') as stream:
    entry = ELFFile(stream).header.e_entry
Path(sys.argv[2]).write_text(f'#define UK_GUEST_ENTRY {entry:#x}UL\n')
