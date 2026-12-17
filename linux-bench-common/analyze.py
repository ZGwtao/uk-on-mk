# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Validate Linux delivery logs; summarise repeated-process runs, not reboot trials."""
import argparse
import csv
import statistics
from pathlib import Path


def percentile(values, quantile):
    ordered = sorted(values)
    position = (len(ordered) - 1) * quantile
    low = int(position)
    high = min(low + 1, len(ordered) - 1)
    return ordered[low] + (ordered[high] - ordered[low]) * (position - low)


def parse(path):
    lines = path.read_text(errors='replace').splitlines()
    assert 'DELIVERY|PASS: all sequences, payloads and resumptions verified' in lines, f'{path}: no PASS'
    assert not any('DELIVERY|FAIL' in line for line in lines), f'{path}: failure present'
    metadata = next(line.split(',') for line in lines if line.startswith('META,'))
    is_pd = metadata[1] == 'pd' and metadata[2] == 'x86_64_generic'
    if is_pd:
        cpus = next(line.split(',') for line in lines if line.startswith('CPUS,'))
        host = ['HOST', 'seL4', metadata[3], metadata[2], 'receiver_cpu', cpus[2], 'source_cpu', cpus[6]]
    else:
        host = next(line.split(',') for line in lines if line.startswith('HOST,'))
    clock = next(line.split(',') for line in lines if line.startswith('CLOCK_FINAL,'))
    assert any(line.startswith('CLOCK,2,') for line in lines), f'{path}: no final clock check'
    if is_pd:
        assert metadata[3] in ('smp-debug', 'smp-benchmark')
    else:
        assert metadata[3] == 'linux' and metadata[1] in ('linux-signal', 'linux-kvm')
    frequency, repeats = int(metadata[4]), int(metadata[6])
    bound = int(clock[4])
    cases = {}
    for line in lines:
        if line.startswith('C,'):
            fields = list(map(int, line.split(',')[1:]))
            assert len(fields) == 14
            repeat, case, mode, rate, work, start, end, progress, count, handled, resumed, callbacks, drain, stride = fields
            assert count == handled == resumed
            assert end > start and progress > 0
            assert mode == 0 or callbacks > 0
            key = (repeat, case)
            assert key not in cases
            cases[key] = dict(repeat=repeat, case=case, mode=mode, requested_hz=rate, work=work,
                              duration_ticks=end-start, progress=progress, count=count,
                              callbacks=callbacks, drain_ticks=drain, stride=stride, samples=[])
        elif line.startswith('S,'):
            repeat, case, sequence, late, entry, service, resume, relay = map(int, line.split(',')[1:])
            record = cases[(repeat, case)]
            assert entry >= -bound and min(late, service, resume) >= 0
            assert relay == -1
            record['samples'].append((sequence, late, entry, service, resume))
    assert len(cases) == 9 * repeats, f'{path}: incomplete cases'
    result = []
    for record in cases.values():
        expected = list(range(1, record['count'] + 1, record['stride']))
        assert [sample[0] for sample in record['samples']] == expected
        baseline = next(c for c in cases.values() if c['repeat'] == record['repeat'] and c['mode'] == 0)
        throughput = record['progress'] * frequency / record['duration_ticks']
        baseline_throughput = baseline['progress'] * frequency / baseline['duration_ticks']
        row = dict(log=path.name, backend='sel4-pd' if is_pd else metadata[1], kernel=host[2], hostname=host[3],
                   receiver_cpu=host[5], source_cpu=host[7], repeat=record['repeat'],
                   mode=record['mode'], handler_steps=record['work'], requested_hz=record['requested_hz'],
                   actual_hz=record['count'] * frequency / record['duration_ticks'],
                   throughput=throughput, retained_pct=100 * throughput / baseline_throughput,
                   events=record['count'], callbacks=record['callbacks'],
                   samples=len(record['samples']), clock_bound_ns=bound * 1e9 / frequency)
        if record['samples']:
            for index, name in [(1, 'lateness'), (2, 'entry'), (3, 'service'), (4, 'resume')]:
                values = [sample[index] * 1e9 / frequency for sample in record['samples']]
                row[f'{name}_p50_ns'] = percentile(values, .5)
                row[f'{name}_p99_ns'] = percentile(values, .99)
        result.append(row)
    print(f'{path}: PASS ({len(cases)} cases, {sum(c["count"] for c in cases.values())} events)')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('logs', nargs='+', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    rows = [row for path in args.logs for row in parse(path)]
    identities = {(r['kernel'], r['hostname'], r['receiver_cpu'], r['source_cpu']) for r in rows}
    assert len(identities) == 1, 'do not combine different machines/kernels/CPU placements'
    if args.output:
        args.output.mkdir(parents=True, exist_ok=True)
        columns = sorted({key for row in rows for key in row})
        with (args.output / 'summary.csv').open('w') as output:
            writer = csv.DictWriter(output, columns)
            writer.writeheader()
            writer.writerows(rows)
    for backend in sorted({r['backend'] for r in rows}):
        latency = [r['entry_p50_ns'] for r in rows if r['backend'] == backend
                   and r['mode'] == 1 and r['handler_steps'] == 0]
        retained = [r['retained_pct'] for r in rows if r['backend'] == backend
                    and r['requested_hz'] == 50000 and r['handler_steps'] == 0]
        print(f'{backend}: median service-start p50 = {statistics.median(latency)/1000:.3f} us; '
              f'50k/s retained throughput = {statistics.median(retained):.3f}%')
    print('Counter ticks, not CPU cycles. Values are per-case medians; no independent-reboot CI.')


if __name__ == '__main__':
    main()
