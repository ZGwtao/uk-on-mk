# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
import argparse
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument('--receiver-cpu', type=int, default=2)
p.add_argument('--source-cpu', type=int, default=4)
p.add_argument('--output', type=Path, required=True)
a = p.parse_args()
a.output.write_text(f'''<?xml version="1.0" encoding="UTF-8"?>
<system>
    <memory_region name="shared" size="0x200000" page_size="0x200000" />
    <memory_region name="guest_ram" size="0x8000000" page_size="0x200000" />
    <memory_region name="tsc" prefill_bootinfo="x86_tsc_freq" />
    <protection_domain name="vmm" priority="80" cpu="{a.receiver_cpu}" budget="1000" period="1000" stack_size="0x20000">
        <program_image path="vmm.elf" />
        <map mr="shared" vaddr="0x60000000" perms="rw" />
        <map mr="guest_ram" vaddr="0x80000000" perms="rw" />
        <virtual_machine name="unikraft">
            <vcpu id="0" cpu="{a.receiver_cpu}" />
            <map mr="guest_ram" vaddr="0" perms="rwx" cached="true" />
            <map mr="shared" vaddr="0x60000000" perms="rw" cached="true" />
        </virtual_machine>
    </protection_domain>
    <protection_domain name="source" priority="80" cpu="{a.source_cpu}" stack_size="0x10000">
        <program_image path="source.elf" />
        <map mr="shared" vaddr="0x60000000" perms="rw" />
        <map mr="tsc" vaddr="0x70000000" perms="r" setvar_vaddr="source_tsc_info" />
        <ioport id="0" addr="0x3f8" size="8" />
    </protection_domain>
    <channel><end pd="source" id="0" /><end pd="vmm" id="0" /></channel>
</system>
''')
