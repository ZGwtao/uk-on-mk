# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Root-only vb-105 run; restore CPU frequency limits even if a benchmark fails."""
import argparse
import json
import os
from pathlib import Path
import signal
import subprocess
import time

parser = argparse.ArgumentParser()
parser.add_argument('directory', type=Path)
parser.add_argument('--target-khz', type=int, default=4400000)
args = parser.parse_args()
root = args.directory.resolve()
output = root/'output'
output.mkdir(exist_ok=False)
policies = sorted({(Path('/sys/devices/system/cpu')/f'cpu{cpu}/cpufreq').resolve()
                   for cpu in (2, 4, 8, 10)})
names = ('scaling_min_freq', 'scaling_max_freq', 'scaling_governor', 'energy_performance_preference')


def snapshot():
    return {str(policy): {name: (policy/name).read_text().strip() for name in names} for policy in policies}


def save(name, data):
    (output/name).write_text(json.dumps(data, indent=2)+'\n')


def limits(policy, low, high):
    if low <= int((policy/'scaling_max_freq').read_text()):
        (policy/'scaling_min_freq').write_text(f'{low}\n')
    (policy/'scaling_max_freq').write_text(f'{high}\n')
    (policy/'scaling_min_freq').write_text(f'{low}\n')


def run(binary, name):
    print('RUN', name, flush=True)
    with (output/name).open('w') as stream:
        subprocess.run([str(root/binary), str(root/'guest.elf'), '2', '4'],
                       stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=180)
    text = (output/name).read_text()
    assert 'DELIVERY|PASS: all sequences, payloads and resumptions verified' in text
    assert 'UKTEST|PASS:' in text and 'KVMEXITS,' in text
    assert 'FAIL:' not in text
    assert len([line for line in text.splitlines() if line.startswith('C,')]) == 81
    assert len([line for line in text.splitlines() if line.startswith('XCLOCK,')]) == 2


def interrupted(number, frame):
    raise SystemExit(f'interrupted by signal {number}')


assert os.geteuid() == 0
for number in (signal.SIGHUP, signal.SIGTERM, signal.SIGINT):
    signal.signal(number, interrupted)
original = snapshot()
save('original-policies.json', original)
with (output/'environment.txt').open('w') as stream:
    subprocess.run(['sh', '-c', 'date -u; uname -a; lscpu; cat /proc/cmdline; '
                    'cat /sys/module/kvm_intel/parameters/enable_apicv; '
                    'cat /sys/devices/system/cpu/intel_pstate/no_turbo'], stdout=stream, check=True)
try:
    subprocess.run(['modprobe', 'msr'], check=True)
    for policy in policies:
        limits(policy, args.target_khz, args.target_khz)
    time.sleep(.2)
    applied = snapshot()
    save('applied-policies.json', applied)
    assert all(value['scaling_min_freq'] == value['scaling_max_freq'] == str(args.target_khz)
               for value in applied.values())
    run('kvm-uk-frequency', 'kvm-frequency-before.log')
    for repeat in range(1, 4):
        run('kvm-uk-bench', f'kvm-{repeat}.log')
    run('kvm-uk-frequency', 'kvm-frequency-after.log')
    (output/'PASS').write_text('All five native Unikraft KVM runs passed; frequency validation is separate.\n')
finally:
    for policy in policies:
        saved = original[str(policy)]
        limits(policy, int(saved['scaling_min_freq']), int(saved['scaling_max_freq']))
    time.sleep(.2)
    restored = snapshot()
    save('restored-policies.json', restored)
    assert original == restored
    print('FREQUENCY_POLICIES_RESTORED', flush=True)
