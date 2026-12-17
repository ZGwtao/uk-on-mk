# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

import argparse
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument('--backend', choices=['pd', 'vm'], required=True)
parser.add_argument('--board', choices=['qemu_virt_aarch64', 'maaxboard'], required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
uart = '''<memory_region name="uart" size="0x1000" phys_addr="0x30860000" />''' if args.board == 'maaxboard' else ''
uart_map = '''<map mr="uart" vaddr="0x70000000" perms="rw" cached="false" setvar_vaddr="uart_regs" />''' if uart else ''
shared = '<map mr="shared" vaddr="0x60000000" perms="rw" />'
if args.backend == 'pd':
    receiver = f'''
    <protection_domain name="receiver" priority="100" passive="true"
                       background_priority="80" cpu="0" budget="1000" period="1000" stack_size="0x10000">
        <program_image path="receiver.elf" />
        {shared}
    </protection_domain>'''
    extra = '<memory_region name="uk_heap" size="0x4000000" page_size="0x200000" />'
    receiver = receiver.replace('</protection_domain>', '<map mr="uk_heap" vaddr="0x200000000" perms="rw" setvar_vaddr="carrels_heap_base" setvar_size="carrels_heap_size" /></protection_domain>')
else:
    extra = '<memory_region name="guest_ram" size="0x8000000" page_size="0x200000" />'
    cpu_map = ''
    if args.board == 'qemu_virt_aarch64':
        extra += '\n<memory_region name="gic_cpu" size="0x1000" phys_addr="0x8040000" />'
        cpu_map = '<map mr="gic_cpu" vaddr="0x8010000" perms="rw" cached="false" />'
    receiver = f'''
    <protection_domain name="receiver" priority="100" cpu="0" stack_size="0x8000">
        <program_image path="receiver.elf" />
        {shared}
        <map mr="guest_ram" vaddr="0x40000000" perms="rw" />
        <virtual_machine name="guest" priority="80" budget="1000" period="1000">
            <vcpu id="0" cpu="0" />
            <map mr="guest_ram" vaddr="0x40000000" perms="rwx" />
            {shared}
            {cpu_map}
        </virtual_machine>
    </protection_domain>'''
args.output.write_text(f'''<?xml version="1.0" encoding="UTF-8"?>
<!-- Copyright 2026, UNSW; SPDX-License-Identifier: BSD-2-Clause -->
<system>
    <memory_region name="shared" size="0x200000" page_size="0x200000" />
    {extra}
    {uart}
    {receiver}
    <protection_domain name="source" priority="80" cpu="1" stack_size="0x8000">
        <program_image path="source.elf" />
        {shared}
        {uart_map}
    </protection_domain>
    <channel>
        <end pd="source" id="0" />
        <end pd="receiver" id="0" />
    </channel>
</system>
''')
