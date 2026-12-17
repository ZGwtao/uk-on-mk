# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Independent Linuxu boot timing controls and resource-counter diagnostics."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import time

BOOT_MAGIC = 0x554b424f4f545041
PROFILE_MAGIC = 0x554b50524f46494c
PREP_MAGIC = 0x554b505245504152
VARIANTS = ['original', 'control', 'prefault', 'profile', 'profile-prefault', 'nohuge', 'profile-nohuge']


def decode(data):
    assert len(data) >= 32
    magic, start, end, passed = struct.unpack_from('<4Q', data)
    assert magic == BOOT_MAGIC and passed == 1 and end > start
    result = dict(start=start, end=end, ticks=end-start, preparation_ticks=0, marks=[], syscalls=[])
    if len(data) == 48:
        magic, preparation = struct.unpack_from('<2Q', data, 32)
        assert magic == PREP_MAGIC
        result['preparation_ticks'] = preparation
    elif len(data) > 32:
        assert len(data) == 32+9384
        magic, version, count, overhead, preparation = struct.unpack_from('<5Q', data, 32)
        assert magic == PROFILE_MAGIC and version == 1 and count == 12
        names = ('phase', 'before', 'after', 'minor_faults', 'major_faults', 'user_us', 'system_us',
                 'voluntary_switches', 'involuntary_switches')
        marks = [dict(zip(names, struct.unpack_from('<9Q', data, 72+i*72))) for i in range(count)]
        assert [m['phase'] for m in marks] == list(range(12))
        for previous, mark in zip(marks, marks[1:]):
            assert mark['before'] >= previous['after']
            assert mark['minor_faults'] >= previous['minor_faults']
        result.update(preparation_ticks=preparation, marker_min_ticks=overhead, marks=marks)
        for number in range(512):
            calls, ticks = struct.unpack_from('<2Q', data, 32+40+16*72+number*16)
            if calls:
                result['syscalls'].append(dict(number=number, count=calls, ticks=ticks))
    else:
        assert len(data) == 32
    return result


def execute(image, cpu):
    reader, writer = os.pipe()
    child = os.fork()
    if child == 0:
        try:
            os.close(reader)
            os.dup2(writer, 3)
            if writer != 3:
                os.close(writer)
            os.set_inheritable(3, True)
            os.sched_setaffinity(0, {cpu})
            os.execl(str(image), str(image))
        finally:
            os._exit(112)
    os.close(writer)
    data = bytearray()
    try:
        while True:
            chunk = os.read(reader, 65536)
            if not chunk:
                break
            data.extend(chunk)
        pid, status, usage = os.wait4(child, 0)
        assert pid == child and status == 0, (image, status)
    except BaseException:
        try:
            os.kill(child, signal.SIGKILL)
            os.waitpid(child, 0)
        except ProcessLookupError:
            pass
        raise
    finally:
        os.close(reader)
    result = decode(data)
    result.update(process_minor_faults=usage.ru_minflt, process_major_faults=usage.ru_majflt,
                  process_user_us=usage.ru_utime*1e6, process_system_us=usage.ru_stime*1e6,
                  process_voluntary_switches=usage.ru_nvcsw, process_involuntary_switches=usage.ru_nivcsw)
    return bytes(data), result


def limits(policy, low, high):
    if low <= int((policy/'scaling_max_freq').read_text()):
        (policy/'scaling_min_freq').write_text(f'{low}\n')
    (policy/'scaling_max_freq').write_text(f'{high}\n')
    (policy/'scaling_min_freq').write_text(f'{low}\n')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('directory', type=Path)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--cpu', type=int, default=2)
    parser.add_argument('--count', type=int, default=100)
    parser.add_argument('--batches', type=int, default=3)
    parser.add_argument('--local', action='store_true')
    args = parser.parse_args()
    root = args.directory.resolve()
    output = (args.output or root/'output').resolve()
    output.mkdir(exist_ok=False)
    (output/'raw').mkdir()
    assert args.local or os.geteuid() == 0
    policies = [] if args.local else sorted({(Path('/sys/devices/system/cpu')/f'cpu{cpu}/cpufreq').resolve()
                                            for cpu in (2, 4, 8, 10)})
    fields = ('scaling_min_freq', 'scaling_max_freq', 'scaling_governor', 'energy_performance_preference')
    def snapshot():
        return {str(p): {f: (p/f).read_text().strip() for f in fields} for p in policies}
    def save(name, value):
        (output/name).write_text(json.dumps(value, indent=2)+'\n')
    original = snapshot()
    save('original-policies.json', original)
    save('binaries.json', {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(root.glob('*.elf'))})
    with (output/'environment.txt').open('w') as stream:
        subprocess.run(['sh', '-c', 'date -u; uname -a; lscpu; cat /proc/cmdline; cat /proc/sys/kernel/randomize_va_space; cat /sys/kernel/mm/transparent_hugepage/enabled; cat /sys/kernel/mm/transparent_hugepage/defrag; cat /sys/devices/system/clocksource/clocksource0/current_clocksource'],
                       stdout=stream, check=True)
    def interrupted(number, frame):
        raise SystemExit(f'interrupted by signal {number}')
    for number in (signal.SIGHUP, signal.SIGTERM, signal.SIGINT):
        signal.signal(number, interrupted)
    try:
        for policy in policies:
            limits(policy, 4400000, 4400000)
        time.sleep(.2)
        save('applied-policies.json', snapshot())
        assert all(p['scaling_min_freq'] == p['scaling_max_freq'] == '4400000' for p in snapshot().values())
        clock = subprocess.check_output([str(root/'boot-linuxu'), str(root/'original.elf'), str(args.cpu), '1'], text=True)
        (output/'clock-before.log').write_text(clock)
        hz = int(next(line.split(',')[2] for line in clock.splitlines() if line.startswith('BOOTMETA,')))
        for variant in VARIANTS:
            data, result = execute(root/(variant+'.elf'), args.cpu)
            (output/'raw'/('smoke-'+variant+'.bin')).write_bytes(data)
            print('SMOKE', variant, result['ticks']*1e6/hz, 'us', flush=True)
        with (output/'runs.jsonl').open('w') as stream:
            for batch in range(args.batches):
                order = VARIANTS[batch:]+VARIANTS[:batch]
                for sample in range(args.count):
                    for variant in order:
                        data, result = execute(root/(variant+'.elf'), args.cpu)
                        name = f'{batch+1}-{sample+1:03d}-{variant}.bin'
                        (output/'raw'/name).write_bytes(data)
                        result.update(variant=variant, batch=batch+1, sample=sample+1, tsc_hz=hz, raw=name)
                        stream.write(json.dumps(result)+'\n')
                stream.flush()
                print('BATCH_PASS', batch+1, args.count, 'boots per variant', flush=True)
        clock = subprocess.check_output([str(root/'boot-linuxu'), str(root/'original.elf'), str(args.cpu), '1'], text=True)
        (output/'clock-after.log').write_text(clock)
        end_hz = int(next(line.split(',')[2] for line in clock.splitlines() if line.startswith('BOOTMETA,')))
        assert abs(end_hz/hz-1) < .005
        (output/'PASS').write_text(f'{args.batches*args.count} fresh boots per variant; all validation checks pass.\n')
    finally:
        for policy in policies:
            saved = original[str(policy)]
            limits(policy, int(saved['scaling_min_freq']), int(saved['scaling_max_freq']))
        time.sleep(.2)
        restored = snapshot()
        save('restored-policies.json', restored)
        assert restored == original
        print('FREQUENCY_POLICIES_RESTORED', flush=True)


if __name__ == '__main__':
    main()
