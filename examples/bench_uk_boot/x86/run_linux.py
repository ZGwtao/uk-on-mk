# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Native vb-105 boot runs with exact restoration of CPU frequency policies."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import time

p = argparse.ArgumentParser()
p.add_argument('directory', type=Path)
a = p.parse_args()
root = a.directory.resolve()
output = root/'output'
assert os.geteuid() == 0
output.mkdir(exist_ok=False)
policies = sorted({(Path('/sys/devices/system/cpu')/f'cpu{cpu}/cpufreq').resolve() for cpu in (2, 4, 8, 10)})
fields = ('scaling_min_freq', 'scaling_max_freq', 'scaling_governor', 'energy_performance_preference')

def save(name, value):
    (output/name).write_text(json.dumps(value, indent=2)+'\n')

def snapshot():
    return {str(policy): {field: (policy/field).read_text().strip() for field in fields} for policy in policies}

def limits(policy, low, high):
    if low <= int((policy/'scaling_max_freq').read_text()):
        (policy/'scaling_min_freq').write_text(str(low)+'\n')
    (policy/'scaling_max_freq').write_text(str(high)+'\n')
    (policy/'scaling_min_freq').write_text(str(low)+'\n')

def run(backend, debug=False):
    count = 5 if debug else 100
    name = backend+('-debug' if debug else '')
    image = root/(name+'.elf')
    print('RUN', name, count, flush=True)
    with (output/(name+'.log')).open('w') as stream:
        subprocess.run([str(root/('boot-'+backend)), str(image), '2', str(count)],
                       stdout=stream, stderr=subprocess.STDOUT, check=True, timeout=120)
    text = (output/(name+'.log')).read_text()
    assert 'BOOT|PASS: fresh images reached main and allocator/RAMFS checks passed' in text
    assert 'FAIL' not in text
    rows = [line.split(',') for line in text.splitlines() if line.startswith('BOOT,')]
    assert len(rows) == count and [int(row[2]) for row in rows] == list(range(1, count+1))
    for row in rows:
        assert row[1] == backend and len(row) == 8
        ticks, hz, start, end, external = map(int, row[3:])
        assert ticks == end-start and ticks > 0 and hz > 0 and external > 0

def interrupted(number, frame):
    raise SystemExit(f'interrupted by signal {number}')

for number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
    signal.signal(number, interrupted)
original = snapshot()
save('original-policies.json', original)
save('binaries.json', {path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                       for path in sorted(root.iterdir()) if path.is_file() and path.suffix != '.log'})
with (output/'environment.txt').open('w') as stream:
    subprocess.run(['sh', '-c', 'date -u; uname -a; lscpu; cat /proc/cmdline; '
                    'cat /sys/module/kvm_intel/parameters/enable_apicv; '
                    'cat /sys/devices/system/cpu/intel_pstate/no_turbo'], stdout=stream, check=True)
try:
    for policy in policies:
        limits(policy, 4400000, 4400000)
    time.sleep(.2)
    save('applied-policies.json', snapshot())
    assert all(v['scaling_min_freq'] == v['scaling_max_freq'] == '4400000' for v in snapshot().values())
    run('linuxu', debug=True)
    run('kvm', debug=True)
    run('linuxu')
    run('kvm')
    (output/'PASS').write_text('Native debug5 and formal100 fresh boots per Linux backend passed.\n')
finally:
    for policy in policies:
        saved = original[str(policy)]
        limits(policy, int(saved['scaling_min_freq']), int(saved['scaling_max_freq']))
    time.sleep(.2)
    restored = snapshot()
    save('restored-policies.json', restored)
    assert original == restored
    print('FREQUENCY_POLICIES_RESTORED', flush=True)
