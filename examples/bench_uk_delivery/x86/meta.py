# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
import argparse
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument('--receiver-cpu', type=int, default=2)
p.add_argument('--source-cpu', type=int, default=4)
p.add_argument('--frequency', action='store_true')
p.add_argument('--output', type=Path, required=True)
a = p.parse_args()
extra_channel = '<channel><end pd="source" id="1" /><end pd="receiver" id="1" /></channel>' if a.frequency else ''
a.output.write_text(f'''<?xml version="1.0" encoding="UTF-8"?>
<system>
    <memory_region name="shared" size="0x200000" page_size="0x200000" />
    <memory_region name="heap" size="0x4000000" page_size="0x200000" />
    <memory_region name="tsc" prefill_bootinfo="x86_tsc_freq" />
    <protection_domain name="receiver" priority="100" passive="true" background_priority="80"
                       cpu="{a.receiver_cpu}" budget="1000" period="1000" stack_size="0x10000">
        <program_image path="receiver.elf" />
        <map mr="shared" vaddr="0x60000000" perms="rw" />
        <map mr="heap" vaddr="0x200000000" perms="rw" setvar_vaddr="carrels_heap_base" setvar_size="carrels_heap_size" />
        <map mr="tsc" vaddr="0x70000000" perms="r" setvar_vaddr="carrels_tsc_info" />
    </protection_domain>
    <protection_domain name="source" priority="80" cpu="{a.source_cpu}" stack_size="0x10000">
        <program_image path="source.elf" />
        <map mr="shared" vaddr="0x60000000" perms="rw" />
        <map mr="tsc" vaddr="0x70000000" perms="r" setvar_vaddr="source_tsc_info" />
        <ioport id="0" addr="0x3f8" size="8" />
    </protection_domain>
    <channel><end pd="source" id="0" /><end pd="receiver" id="0" /></channel>
    {extra_channel}
</system>
''')
