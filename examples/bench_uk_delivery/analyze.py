# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Validate Unikraft delivery logs and compare within-workload baselines."""
import argparse
import csv
import hashlib
import json
import statistics
from pathlib import Path

PASS = 'DELIVERY|PASS: all sequences, payloads and resumptions verified'
WORKLOADS = {0: 'compute', 1: 'alloc-256B', 2: 'ramfs-256B'}


def percentile(values, quantile):
    if not values:
        return None
    values = sorted(values)
    position = (len(values) - 1) * quantile
    lower = int(position)
    upper = min(lower + 1, len(values) - 1)
    return values[lower] + (values[upper] - values[lower]) * (position - lower)


def load(path):
    text = path.read_text(errors='replace')
    assert PASS in text, f'{path}: missing completion marker'
    assert 'UKTEST|PASS:' in text, f'{path}: missing startup IRQ tests'
    assert 'DELIVERY|FAIL:' not in text and 'MON|ERROR:' not in text, path
    meta = None
    cases, workloads, quantiles = {}, {}, {}
    for line in text.splitlines():
        parts = line.strip().split(',')
        if parts[0] == 'META':
            assert len(parts) == 8 and meta is None
            meta = dict(zip(['backend', 'board', 'config', 'frequency', 'batch', 'repeats', 'read_ticks'], parts[1:]))
            for name in ('frequency', 'batch', 'repeats', 'read_ticks'):
                meta[name] = int(meta[name])
        elif parts[0] == 'Q':
            repeat, case, metric, count, low50, high50, low99, high99, maximum = map(int, parts[1:])
            assert metric in range(6) and count > 0
            assert 0 <= low50 <= high50 <= low99 <= high99 <= maximum
            key = repeat, case
            values = quantiles.setdefault(key, {})
            assert metric not in values
            fraction50 = ((count - 1)*50 % 100)/100
            fraction99 = ((count - 1)*99 % 100)/100
            values[metric] = {'count': count, 'p50': low50+(high50-low50)*fraction50,
                              'p99': low99+(high99-low99)*fraction99, 'max': maximum}
        elif parts[0] == 'W':
            repeat, case, workload, completed = map(int, parts[1:])
            assert (repeat, case) not in workloads
            workloads[repeat, case] = workload, completed
        elif parts[0] == 'C':
            names = ['repeat', 'case', 'mode', 'rate', 'work', 'start', 'end', 'progress',
                     'published', 'handled', 'resumed', 'callbacks', 'drain', 'stride']
            assert len(parts) == len(names) + 1
            case = dict(zip(names, map(int, parts[1:])))
            key = case['repeat'], case['case']
            assert key not in cases
            case['samples'] = []
            case['bottom'] = []
            case['workload'], case['bottom_done'] = workloads[key]
            cases[key] = case
        elif parts[0] == 'S':
            repeat, case, sequence, late, entry, service, resume, relay = map(int, parts[1:])
            assert min(late, entry, service, resume) >= 0
            cases[repeat, case]['samples'].append(dict(sequence=sequence, late=late, entry=entry,
                                                      service=service, resume=resume, relay=relay))
        elif parts[0] == 'B':
            repeat, case, sequence, start, end = map(int, parts[1:])
            assert 0 <= start <= end
            cases[repeat, case]['bottom'].append(dict(sequence=sequence, bottom_start=start, bottom_end=end))
    assert meta and meta['frequency'] > 0
    assert len(cases) == len(workloads) == 27 * meta['repeats']
    for repeat in range(1, meta['repeats'] + 1):
        for workload in WORKLOADS:
            selected = [c for c in cases.values() if (c['repeat'], c['workload']) == (repeat, workload)]
            assert len(selected) == 9
            assert sum(c['mode'] == 0 for c in selected) == 1
            assert sum(c['mode'] == 1 for c in selected) == 2
            assert sum(c['mode'] == 2 for c in selected) == 6
    for key, case in cases.items():
        case['quantiles'] = quantiles.get(key, {})
        if quantiles and case['published']:
            assert len(case['quantiles']) == 6
            assert all(q['count'] == case['published'] for q in case['quantiles'].values())
        assert case['end'] > case['start']
        assert case['published'] == case['handled'] == case['resumed'] == case['bottom_done']
        expected = list(range(1, case['published'] + 1, case['stride']))
        assert [s['sequence'] for s in case['samples']] == expected
        assert [s['sequence'] for s in case['bottom']] == expected
        for upper, bottom in zip(case['samples'], case['bottom']):
            assert bottom['bottom_start'] >= upper['entry'] + upper['service']
            if meta['backend'] in ('vm', 'kvm', 'libvmm', 'linuxu') and case['mode'] == 1:
                assert 0 <= upper['relay'] <= upper['entry']
        if case['mode'] == 0:
            assert case['progress'] > 0 and case['published'] == 0
    print(f'{path.name}: PASS, {len(cases)} cases, {sum(c["published"] for c in cases.values())} events')
    return meta, list(cases.values())


def summarise(path, meta, cases):
    rows = []
    for case in cases:
        baseline_key = case['repeat'], case['workload'], 0
        baseline = next(c for c in cases if (c['repeat'], c['workload'], c['mode']) == baseline_key)
        hz = meta['frequency']
        elapsed = (case['end'] - case['start']) / hz
        baseline_rate = baseline['progress'] * hz / (baseline['end'] - baseline['start'])
        throughput = case['progress'] / elapsed
        row = dict(log=path.name, backend=meta['backend'], board=meta['board'], config=meta['config'],
                   repeat=case['repeat'], case=case['case'], workload=WORKLOADS[case['workload']],
                   mode=case['mode'], requested_hz=case['rate'], handler_steps=case['work'],
                   work_units_s=throughput, retained_pct=throughput/baseline_rate*100,
                   actual_hz=case['published']/elapsed, duration_ms=elapsed*1000,
                   events=case['published'], callbacks=case['callbacks'],
                   quantiles='full-journal' if case['quantiles'] else f'stride{case["stride"]}',
                   drain_us=case['drain']*1e6/hz, frequency_hz=hz, read_ticks=meta['read_ticks'])
        for metric in ('late', 'entry', 'service', 'resume', 'relay', 'bottom_start', 'bottom_end'):
            samples = case['bottom'] if metric.startswith('bottom') else case['samples']
            values = [s[metric]*1e6/hz for s in samples if s[metric] >= 0]
            for q, label in ((.5, 'p50'), (.99, 'p99'), (1, 'max')):
                value = percentile(values, q)
                metrics = ('late', 'entry', 'service', 'resume', 'bottom_start', 'bottom_end')
                if metric in metrics and case['quantiles']:
                    full = case['quantiles'][metrics.index(metric)][label]*1e6/hz
                    if case['stride'] == 1:
                        assert abs(full-value) < 1e-6, 'full-journal quantile disagrees with complete raw samples'
                    value = full
                row[f'{metric}_{label}_us'] = value
        rows.append(row)
    return rows


def select(rows, backend, workload, mode, work=0, rate=0):
    key = backend, workload, mode, work, rate
    return [r for r in rows if (r['backend'], r['workload'], r['mode'],
                               r['handler_steps'], r['requested_hz']) == key]


def boot_values(rows, field):
    return [statistics.median(r[field] for r in rows if r['log'] == log)
            for log in sorted({r['log'] for r in rows})]


def middle(rows, field):
    return statistics.median(boot_values(rows, field))


def report(rows, output):
    lines = ['# MaaXBoard: Unikraft PD versus Unikraft VM', '',
             'All formal logs use the same MaaXBoard smp-benchmark kernel. '
             'Values are medians of per-boot medians of within-boot repetitions. '
             'Entry and bottom completion run through the real Unikraft platform/scheduler. '
             'Rates are open-loop; all published events must be handled, resumed and processed by the bottom worker.', '',
             '| Workload | Backend | Baseline units/s | Entry p50 us | Entry p99 us | Bottom completion p50 us |',
             '| --- | --- | ---: | ---: | ---: | ---: |']
    for workload in WORKLOADS.values():
        for backend in ('pd', 'vm'):
            baseline = select(rows, backend, workload, 0)
            latency = select(rows, backend, workload, 1)
            lines.append(f'| {workload} | {backend} | {middle(baseline, "work_units_s"):.0f} | '
                         f'{middle(latency, "entry_p50_us"):.3f} | {middle(latency, "entry_p99_us"):.3f} | '
                         f'{middle(latency, "bottom_end_p50_us"):.3f} |')
    lines += ['', '| Workload | Handler steps | Events/s | PD retained % | VM retained % |',
              '| --- | ---: | ---: | ---: | ---: |']
    for workload in WORKLOADS.values():
        for work in (0, 64):
            for rate in (1000, 10000, 50000):
                pd = middle(select(rows, 'pd', workload, 2, work, rate), 'retained_pct')
                vm = middle(select(rows, 'vm', workload, 2, work, rate), 'retained_pct')
                lines.append(f'| {workload} | {work} | {rate} | {pd:.3f} | {vm:.3f} |')
    lines += ['', 'High-rate stride16 latency samples can alias periodic cooperative yields. '
              'They are retained in CSV but are not used here to claim all-event tail latency. '
              'See LATENCY_AUDIT.md for separate full-journal quantiles. '
              'The common 160-byte top-half code is identical in the final linked images. '
              'Ordinary and bottom functions share source but differ after platform-dependent '
              'inlining/data layout; full disassembly and hashes are retained.']
    lines += ['', 'A compute unit is 64 xorshift steps. An allocation unit allocates 256 bytes, '
              'writes/validates 32 words, then frees it. A RAMFS unit performs 256-byte pwrite/pread '
              'and validates every byte. Every event bottom half allocates 128 bytes, writes/validates 16 '
              'words and frees it. Main yields every 16 units; cooperative scheduling is retained.', '',
              'Each backend is normalised to its own same-workload, same-repeat no-event baseline. '
              'The common application source and optimisation are shared, but platform and IRQ code differ. '
              'PD uses a 64MiB explicit heap; VM has 128MiB guest RAM including image/heap. '
              'Guest stage-1 MMU and caches are enabled; no memory-mapped devices are used in timed workload. '
              'CPU0 receives; CPU1 produces events. The source reads CNTPCT and uses CNTFRQ for conversion, '
              'not CPU-cycle counts. No timestamp overhead is subtracted. '
              'The seL4 kernel, full SCs and physical core placement match between backends. '
              'PD uses the local physical-counter clock; VM uses its native generic timer clock.', '',
              'Entry includes publication, runtime/vector dispatch and common bookkeeping before handler computation. '
              'Observed return includes the remaining ordinary operation. Bottom completion includes cooperative '
              'scheduling delay, coalescing and queued work; it is not an isolated context-switch cost. '
              'Latency percentiles use linear interpolation; high-rate samples use stride16. '
              'All-event counts and throughput cover the whole timing window; drain is recorded separately. '
              'This is a synthetic LibOS workload, not networking or a complete application benchmark.', '']
    (output/'RESULTS.md').write_text('\n'.join(lines))


def plots(rows, output):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    plt.rcParams.update({'font.family': 'sans-serif', 'font.size': 9})
    fig, axes = plt.subplots(2, 3, figsize=(13, 7), layout='constrained')
    for column, workload in enumerate(WORKLOADS.values()):
        for backend, color in (('pd', '#276fbf'), ('vm', '#d95f02')):
            for axis, work in zip(axes[:, column], (0, 64)):
                x, y, low, high = [], [], [], []
                for rate in (1000, 10000, 50000):
                    selected = select(rows, backend, workload, 2, work, rate)
                    values = boot_values(selected, 'retained_pct')
                    centre = statistics.median(values)
                    x.append(middle(selected, 'actual_hz'))
                    y.append(centre)
                    low.append(centre-min(values))
                    high.append(max(values)-centre)
                axis.errorbar(x, y, yerr=[low, high], marker='o', capsize=3, label=backend.upper(), color=color)
                axis.set(xscale='log', ylim=(0, 100), xlabel='Actual events/s', ylabel='Retained throughput (%)',
                         title=f'{workload}, {work} extra handler steps')
                axis.grid(alpha=.25)
                axis.legend()
    fig.suptitle('MaaXBoard / Unikraft LibOS / PD Notification versus VM IRQ\nMedian of boot medians; error bars show boot-median range')
    fig.savefig(output/'throughput.png', dpi=180)
    fig.savefig(output/'throughput.svg')


def audit_report(paths, primary, output):
    rows = []
    for path in paths:
        meta, cases = load(path)
        assert meta['board'] == 'maaxboard' and meta['config'] == 'smp-benchmark'
        current = summarise(path, meta, cases)
        for row, case in zip(current, cases):
            if case['published']:
                assert row['quantiles'] == 'full-journal'
            row['sampled_bottom_p99_us'] = percentile(
                [item['bottom_end']*1e6/meta['frequency'] for item in case['bottom']], .99)
        rows.extend(current)
    with (output/'latency-audit.csv').open('w') as stream:
        writer = csv.DictWriter(stream, rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    lines = ['# Full-journal latency audit', '',
             'One supplementary MaaXBoard smp-benchmark boot per backend, three within-boot '
             'repetitions per workload. Receiver ELFs are copied byte-for-byte from the formal '
             'experiment. The source computes quantiles from every journal record after timing, '
             'using 128KiB of extra source-side scratch storage. No timestamp or sampling operation '
             'is added inside the timed receiver path. These runs are kept separate from the '
             'six primary throughput boots.', '',
             'Q records contain both bounding order statistics for exact linearly interpolated '
             'p50/p99 and the maximum. Every full-journal metric is cross-checked against complete '
             'raw samples in low-load cases, in QEMU and on hardware. The 50k table uses zero extra '
             'upper-half steps and all 5000 events per case. Values are medians of three repetitions.', '',
             '| Workload | Backend | Full entry p99 us | Full bottom completion p99 us | Stride16 bottom p99 us | Audit retained % | Primary retained % |',
             '| --- | --- | ---: | ---: | ---: | ---: | ---: |']
    differences = []
    for workload in WORKLOADS.values():
        for backend in ('pd', 'vm'):
            selected = select(rows, backend, workload, 2, 0, 50000)
            reference = select(primary, backend, workload, 2, 0, 50000)
            measured = middle(selected, 'retained_pct')
            original = middle(reference, 'retained_pct')
            differences.append(abs(measured-original))
            lines.append(f'| {workload} | {backend} | {middle(selected, "entry_p99_us"):.3f} | '
                         f'{middle(selected, "bottom_end_p99_us"):.3f} | '
                         f'{middle(selected, "sampled_bottom_p99_us"):.3f} | {measured:.3f} | {original:.3f} |')
    lines += ['', f'Maximum audit/primary retention difference in this table: {max(differences):.3f} percentage points.', '',
              'The sampled and full quantiles in each audit row describe the same timed case. '
              'Their difference demonstrates sampling alias directly; it is not a comparison '
              'between different boots. Throughput and event counts in the primary dataset '
              'already cover every event and are unaffected by this latency sampling issue. '
              'The cooperative 16-unit yield cadence remains part of the workload; full bottom '
              'completion includes its scheduling delay and queueing, not just IRQ delivery.', '']
    (output/'LATENCY_AUDIT.md').write_text('\n'.join(lines))
    (output/'audit-raw-hashes.json').write_text(json.dumps(
        {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}, indent=2)+'\n')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('logs', type=Path, nargs='+')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--validate-only', action='store_true')
    parser.add_argument('--audit-logs', type=Path, nargs='+')
    args = parser.parse_args()
    rows = []
    for path in args.logs:
        meta, cases = load(path)
        if not args.validate_only:
            assert meta['board'] == 'maaxboard' and meta['config'] == 'smp-benchmark'
        rows.extend(summarise(path, meta, cases))
    args.output.mkdir(parents=True, exist_ok=True)
    with (args.output/'summary.csv').open('w') as stream:
        writer = csv.DictWriter(stream, rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    if not args.validate_only:
        report(rows, args.output)
        plots(rows, args.output)
        if args.audit_logs:
            audit_report(args.audit_logs, rows, args.output)
    manifest = {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in args.logs}
    (args.output/'raw-hashes.json').write_text(json.dumps(manifest, indent=2)+'\n')


if __name__ == '__main__':
    main()
