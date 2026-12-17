# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
import argparse
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument('--receiver-cpu', type=int, default=2)
parser.add_argument('--source-cpu', type=int, default=4)
parser.add_argument('--output', type=Path, required=True)
parser.add_argument('--frequency', action='store_true')
args = parser.parse_args()
assert args.receiver_cpu != args.source_cpu
frequency_mr = ''
frequency_map = ''
frequency_channel = '<channel><end pd="source" id="1" /><end pd="receiver" id="1" /></channel>' if args.frequency else ''
args.output.write_text(f'''<?xml version="1.0" encoding="UTF-8"?>
<!-- Copyright 2026, UNSW; SPDX-License-Identifier: BSD-2-Clause -->
<system>
    {frequency_mr}
    <memory_region name="shared" size="0x200000" page_size="0x200000" />
    <memory_region name="tsc_freq" prefill_bootinfo="x86_tsc_freq" />
    <protection_domain name="receiver" priority="100" passive="true"
                       background_priority="80" cpu="{args.receiver_cpu}" budget="1000" period="1000">
        <program_image path="receiver.elf" />
        {frequency_map}
        <map mr="shared" vaddr="0x60000000" perms="rw" />
    </protection_domain>
    <protection_domain name="source" priority="80" cpu="{args.source_cpu}" stack_size="0x8000">
        <program_image path="source.elf" />
        {frequency_map}
        <map mr="shared" vaddr="0x60000000" perms="rw" />
        <map mr="tsc_freq" vaddr="0x70000000" perms="r" setvar_vaddr="bootinfo_tsc_freq" />
        <ioport id="0" addr="0x3f8" size="8" />
    </protection_domain>
    <channel>
        <end pd="source" id="0" />
        <end pd="receiver" id="0" />
    </channel>
    {frequency_channel}
</system>
''')
