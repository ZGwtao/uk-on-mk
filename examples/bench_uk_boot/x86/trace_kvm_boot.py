# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Isolated, PID-filtered KVM tracepoints; diagnostic timings only."""
import argparse
import json
import os
from pathlib import Path
import signal
import time

from run_breakdown import limits
from run_kvm_breakdown import validate


def capture(root, output, instance, mode, index):
    name = f'{mode}-{index}'
    with (output/(name+'.boot.log')).open('w') as log:
        child = os.fork()
        if child == 0:
            os.dup2(log.fileno(), 1)
            os.dup2(log.fileno(), 2)
            os.kill(os.getpid(), signal.SIGSTOP)
            os.execl(str(root/'boot-kvm-analysis'), 'boot-kvm-analysis',
                     str(root/'profile.elf'), '2', '1', mode)
            os._exit(112)
        try:
            _, status = os.waitpid(child, os.WUNTRACED)
            assert os.WIFSTOPPED(status)
            (instance/'trace').write_text('')
            for event in ['kvm_entry', 'kvm_exit', 'kvm_page_fault', 'kvm_write_tsc_offset']:
                directory = instance/'events/kvm'/event
                (directory/'filter').write_text(f'common_pid == {child}')
            (instance/'tracing_on').write_text('1')
            os.kill(child, signal.SIGCONT)
            deadline = time.monotonic()+30
            while True:
                result, status = os.waitpid(child, os.WNOHANG)
                if result:
                    assert os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0
                    child = 0
                    break
                assert time.monotonic() < deadline, 'trace child timed out'
                time.sleep(.01)
        finally:
            (instance/'tracing_on').write_text('0')
            if child:
                os.kill(child, signal.SIGKILL)
                os.waitpid(child, 0)
    text = (instance/'trace').read_text()
    assert 'kvm_exit:' in text and 'kvm_entry:' in text
    (output/(name+'.trace')).write_text(text)
    stats = (instance/'per_cpu/cpu2/stats').read_text()
    (output/(name+'.trace-stats')).write_text(stats)
    assert 'overrun: 0' in stats and 'dropped events: 0' in stats
    validate((output/(name+'.boot.log')).read_text(), 1, True)
    print('TRACE_PASS', name, flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('directory', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--count', type=int, default=5)
    args = parser.parse_args()
    root = args.directory.resolve()
    output = args.output.resolve()
    output.mkdir(exist_ok=False)
    instance = Path('/sys/kernel/tracing/instances')/f'ukboot-{os.getpid()}'
    instance.mkdir()
    policies = sorted({(Path('/sys/devices/system/cpu')/f'cpu{cpu}/cpufreq').resolve() for cpu in (2, 4, 8, 10)})
    original = {str(p): {f: (p/f).read_text().strip() for f in ['scaling_min_freq', 'scaling_max_freq']} for p in policies}
    (output/'original-policies.json').write_text(json.dumps(original, indent=2)+'\n')

    def interrupted(number, frame):
        raise SystemExit(f'interrupted by signal {number}')

    for number in (signal.SIGHUP, signal.SIGTERM, signal.SIGINT):
        signal.signal(number, interrupted)
    try:
        for policy in policies:
            limits(policy, 4400000, 4400000)
        time.sleep(.2)
        (instance/'tracing_on').write_text('0')
        (instance/'trace_clock').write_text('x86-tsc')
        (instance/'buffer_size_kb').write_text('1024')
        for event in ['kvm_entry', 'kvm_exit', 'kvm_page_fault', 'kvm_write_tsc_offset']:
            directory = instance/'events/kvm'/event
            (output/(event+'.format')).write_text((directory/'format').read_text())
            (directory/'enable').write_text('1')
        (output/'trace-clock.txt').write_text((instance/'trace_clock').read_text())
        for mode in ['normal', 'nohuge', 'prefault']:
            for index in range(1, args.count+1):
                capture(root, output, instance, mode, index)
        (output/'PASS').write_text('PID-filtered KVM traces; no lost events; diagnostic timings only.\n')
    finally:
        (instance/'tracing_on').write_text('0')
        for event in ['kvm_entry', 'kvm_exit', 'kvm_page_fault', 'kvm_write_tsc_offset']:
            (instance/'events/kvm'/event/'enable').write_text('0')
        instance.rmdir()
        for policy in policies:
            saved = original[str(policy)]
            limits(policy, int(saved['scaling_min_freq']), int(saved['scaling_max_freq']))
        time.sleep(.2)
        restored = {str(p): {f: (p/f).read_text().strip() for f in ['scaling_min_freq', 'scaling_max_freq']} for p in policies}
        (output/'restored-policies.json').write_text(json.dumps(restored, indent=2)+'\n')
        assert original == restored
        print('FREQUENCY_POLICIES_RESTORED', flush=True)


if __name__ == '__main__':
    main()
