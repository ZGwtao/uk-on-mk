# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Native KVM boot controls with reversible frequency policies and raw logs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import time

from run_breakdown import limits

CASES = [('original', 'boot-kvm-original', 'original.elf', None),
         ('normal', 'boot-kvm-analysis', 'control.elf', 'normal'),
         ('nohuge', 'boot-kvm-analysis', 'control.elf', 'nohuge'),
         ('prefault', 'boot-kvm-analysis', 'control.elf', 'prefault'),
         ('profile-normal', 'boot-kvm-analysis', 'profile.elf', 'normal'),
         ('profile-nohuge', 'boot-kvm-analysis', 'profile.elf', 'nohuge'),
         ('profile-prefault', 'boot-kvm-analysis', 'profile.elf', 'prefault')]
PHASE_ORDER = [0, 12, 4, 13, 14, 15, 16, 5, 6, 7, 18, 19, 20, 17, 8, 9, 10, 11]


def validate(text, count, profile):
    assert 'BOOT|PASS: fresh images reached main and allocator/RAMFS checks passed' in text
    assert 'FAIL' not in text
    boots = [line.split(',') for line in text.splitlines() if line.startswith('BOOT,')]
    assert len(boots) == count
    marks = [line.split(',') for line in text.splitlines() if line.startswith('BOOTPHASE,')]
    assert len(marks) == (count * len(PHASE_ORDER) if profile else 0)
    for index, boot in enumerate(boots, 1):
        assert int(boot[2]) == index
        ticks, hz, start, end, external = map(int, boot[3:])
        assert ticks == end-start and ticks > 0 and hz > 0 and external > 0
        if profile:
            selected = [line for line in marks if int(line[1]) == index]
            assert [int(line[2]) for line in selected] == PHASE_ORDER
            times = [int(line[3]) for line in selected]
            assert times == sorted(times) and times[0] >= start and times[-1] >= end


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('directory', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--count', type=int, default=100)
    parser.add_argument('--batches', type=int, default=3)
    args = parser.parse_args()
    assert os.geteuid() == 0
    root = args.directory.resolve()
    output = args.output.resolve()
    output.mkdir(exist_ok=False)
    policies = sorted({(Path('/sys/devices/system/cpu')/f'cpu{cpu}/cpufreq').resolve() for cpu in (2, 4, 8, 10)})
    fields = ('scaling_min_freq', 'scaling_max_freq', 'scaling_governor', 'energy_performance_preference')

    def snapshot():
        return {str(p): {f: (p/f).read_text().strip() for f in fields} for p in policies}

    def save(name, value):
        (output/name).write_text(json.dumps(value, indent=2)+'\n')

    def run(case, name, count):
        variant, host, image, mode = case
        command = [str(root/host), str(root/image), '2', str(count)]
        if mode:
            command.append(mode)
        with (output/name).open('w') as stream:
            subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=120)
        validate((output/name).read_text(), count, variant.startswith('profile-'))
        print('PASS', name, flush=True)

    original = snapshot()
    save('original-policies.json', original)
    save('binaries.json', {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(root.iterdir()) if p.is_file()})
    with (output/'environment.txt').open('w') as stream:
        subprocess.run(['sh', '-c', 'date -u; uname -a; lscpu; cat /proc/cmdline; '
                        'cat /sys/kernel/mm/transparent_hugepage/enabled; '
                        'cat /sys/kernel/mm/transparent_hugepage/defrag; '
                        'cat /sys/module/kvm_intel/parameters/enable_apicv'], stdout=stream, check=True)

    def interrupted(number, frame):
        raise SystemExit(f'interrupted by signal {number}')

    for number in (signal.SIGHUP, signal.SIGTERM, signal.SIGINT):
        signal.signal(number, interrupted)
    try:
        for policy in policies:
            limits(policy, 4400000, 4400000)
        time.sleep(.2)
        save('applied-policies.json', snapshot())
        assert all(v['scaling_min_freq'] == v['scaling_max_freq'] == '4400000' for v in snapshot().values())
        for case in CASES:
            run(case, 'smoke-'+case[0]+'.log', 5)
        for batch in range(args.batches):
            order = CASES[batch:]+CASES[:batch]
            for case in order:
                run(case, f'batch-{batch+1}-{case[0]}.log', args.count)
        (output/'PASS').write_text(f'{args.batches} x {args.count} fresh boots per case, plus 5 smoke boots; all checks pass.\n')
    finally:
        for policy in policies:
            saved = original[str(policy)]
            limits(policy, int(saved['scaling_min_freq']), int(saved['scaling_max_freq']))
        time.sleep(.2)
        save('restored-policies.json', snapshot())
        assert snapshot() == original
        print('FREQUENCY_POLICIES_RESTORED', flush=True)


if __name__ == '__main__':
    main()
