# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Reversible, root-only, same-boot APICv on/off comparison on vb-105."""
import argparse
import hashlib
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
module = Path('/sys/module/kvm_intel')
assert os.geteuid() == 0 and module.exists(), 'run as root with modular kvm_intel loaded'
policies = sorted({(Path('/sys/devices/system/cpu')/f'cpu{cpu}/cpufreq').resolve()
                   for cpu in (2, 4, 8, 10)})
names = ('scaling_min_freq', 'scaling_max_freq', 'scaling_governor', 'energy_performance_preference')


def save(name, value):
    (output/name).write_text(json.dumps(value, indent=2)+'\n')


def parameters():
    return {p.name: p.read_text().strip() for p in sorted((module/'parameters').iterdir())}


def policies_snapshot():
    return {str(p): {name: (p/name).read_text().strip() for name in names} for p in policies}


def limits(policy, low, high):
    if low <= int((policy/'scaling_max_freq').read_text()):
        (policy/'scaling_min_freq').write_text(f'{low}\n')
    (policy/'scaling_max_freq').write_text(f'{high}\n')
    (policy/'scaling_min_freq').write_text(f'{low}\n')


def enabled(value):
    return value.lower() in ('y', '1', 'yes')


original_module = parameters()
original_policies = policies_snapshot()
save('original-module.json', original_module)
save('original-policies.json', original_policies)
save('binaries.json', {name: hashlib.sha256((root/name).read_bytes()).hexdigest()
                      for name in ('guest.elf', 'kvm-uk-bench', 'kvm-uk-stats')})
with (output/'environment.txt').open('w') as stream:
    subprocess.run(['sh', '-c', 'date -u; uname -a; lscpu; cat /proc/cmdline; '
                    'cat /sys/devices/system/cpu/intel_pstate/no_turbo'], stdout=stream, check=True)


def set_apicv(active):
    if module.exists() and enabled(parameters()['enable_apicv']) == active:
        return
    if module.exists():
        assert int((module/'refcnt').read_text()) == 0, 'another VM is using kvm_intel'
        subprocess.run(['modprobe', '-r', 'kvm_intel'], check=True)
    subprocess.run(['modprobe', 'kvm_intel', f'enable_apicv={int(active)}'], check=True)
    current = parameters()
    assert enabled(current['enable_apicv']) == active
    for key in ('ept', 'vpid', 'nested', 'flexpriority', 'fasteoi', 'unrestricted_guest'):
        if key in original_module:
            assert current[key] == original_module[key], f'unexpected module option change: {key}'


def run(active, repeat, diagnostic=False):
    state = 'on' if active else 'off'
    name = f'{"audit" if diagnostic else "kvm"}-{state}-{repeat}'
    set_apicv(active)
    before = parameters()
    save(name+'-module-before.json', before)
    current_policies = policies_snapshot()
    assert all(p['scaling_min_freq'] == p['scaling_max_freq'] == str(args.target_khz)
               for p in current_policies.values())
    print('RUN', name, 'enable_apicv='+before['enable_apicv'], flush=True)
    with (output/(name+'.log')).open('w') as stream:
        stream.write(f'APICV,{int(active)}\n')
        stream.write('EXPERIMENT,'+('diagnostic-stats' if diagnostic else 'formal')+'\n')
        stream.flush()
        binary = 'kvm-uk-stats' if diagnostic else 'kvm-uk-bench'
        process = subprocess.Popen([str(root/binary), str(root/'guest.elf'), '2', '4'],
                                   stdout=stream, stderr=subprocess.STDOUT)
        try:
            status = process.wait(timeout=180)
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        assert status == 0, name
    text = (output/(name+'.log')).read_text()
    assert 'DELIVERY|PASS: all sequences, payloads and resumptions verified' in text
    assert 'UKTEST|PASS:' in text and 'KVMEXITS,' in text and 'FAIL:' not in text
    assert len([line for line in text.splitlines() if line.startswith('C,')]) == 81
    assert len([line for line in text.splitlines() if line.startswith('XCLOCK,')]) == 2
    if diagnostic:
        assert 'KVMSTAT,vcpu,exits,' in text
    after = parameters()
    save(name+'-module-after.json', after)
    assert before == after


def interrupted(number, frame):
    raise SystemExit(f'interrupted by signal {number}')


for number in (signal.SIGHUP, signal.SIGINT, signal.SIGTERM):
    signal.signal(number, interrupted)
try:
    for policy in policies:
        limits(policy, args.target_khz, args.target_khz)
    time.sleep(.2)
    save('applied-policies.json', policies_snapshot())
    for repeat, order in ((1, (True, False)), (2, (False, True)), (3, (True, False))):
        for active in order:
            run(active, repeat)
    run(True, 1, diagnostic=True)
    run(False, 1, diagnostic=True)
    (output/'PASS').write_text('Six formal and two separate statistics audit runs passed.\n')
finally:
    try:
        set_apicv(enabled(original_module['enable_apicv']))
        restored = parameters()
        save('restored-module.json', restored)
        assert restored == original_module, 'module option restoration mismatch'
    finally:
        for policy in policies:
            saved = original_policies[str(policy)]
            limits(policy, int(saved['scaling_min_freq']), int(saved['scaling_max_freq']))
        time.sleep(.2)
        restored = policies_snapshot()
        save('restored-policies.json', restored)
        assert restored == original_policies, 'CPU policy restoration mismatch'
        print('APICV_AND_FREQUENCY_RESTORED', flush=True)
