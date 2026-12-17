# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Validate and plot platform-C-entry-to-main latency for fresh x86 Unikraft boots."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import statistics


def load(path, backend, count):
    text = path.read_text(errors='replace')
    assert 'BOOT|PASS: fresh images reached main and allocator/RAMFS checks passed' in text
    assert 'BOOT|FAIL' not in text and 'MON|ERROR' not in text
    records = [line.strip().split(',') for line in text.splitlines() if line.startswith('BOOT,')]
    assert len(records) == count
    rows = []
    for sample, record in enumerate(records, 1):
        assert len(record) == 8 and record[1] == backend and int(record[2]) == sample
        ticks, hz, start, end, external = map(int, record[3:])
        assert ticks == end-start and ticks > 0 and hz > 0
        if rows and backend != 'kvm':
            assert start > rows[-1]['end_ticks'], 'boots overlap or TSC epoch changed'
        rows.append(dict(backend=backend, sample=sample, ticks=ticks, tsc_hz=hz,
                         start_ticks=start, end_ticks=end, latency_us=ticks*1e6/hz,
                         external_report_us=external/1000 if external else '', log=path.name))
    return rows


def quantile(values, fraction):
    values = sorted(values)
    position = (len(values)-1)*fraction
    lower = int(position)
    upper = min(lower+1, len(values)-1)
    return values[lower]+(values[upper]-values[lower])*(position-lower)


def write_csv(path, rows):
    with path.open('w') as stream:
        writer = csv.DictWriter(stream, rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('campaign', type=Path)
    a = p.parse_args()
    root = a.campaign.resolve()
    paths = [('linuxu', root/'linux-output/linuxu.log'), ('kvm', root/'linux-output/kvm.log'),
             ('pd', root/'pd-output/pd-smp-benchmark.log')]
    for name in ('linuxu', 'kvm'):
        load(root/'linux-output'/f'{name}-debug.log', name, 5)
    load(root/'pd-output/pd-smp-debug.log', 'pd', 5)
    assert (root/'linux-output/PASS').exists()
    assert json.loads((root/'linux-output/original-policies.json').read_text()) == json.loads(
        (root/'linux-output/restored-policies.json').read_text())
    applied = json.loads((root/'linux-output/applied-policies.json').read_text())
    assert all(v['scaling_min_freq'] == v['scaling_max_freq'] == '4400000' for v in applied.values())
    rows = [row for backend, path in paths for row in load(path, backend, 100)]
    write_csv(root/'samples.csv', rows)
    summaries = []
    for backend, path in paths:
        values = [r['latency_us'] for r in rows if r['backend'] == backend]
        summaries.append(dict(backend=backend, count=len(values), mean_us=statistics.mean(values),
                              median_us=statistics.median(values), p99_us=quantile(values, .99),
                              min_us=min(values), max_us=max(values), stddev_us=statistics.pstdev(values)))
    write_csv(root/'summary.csv', summaries)
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    plt.rcParams.update({'font.family': 'sans-serif', 'font.size': 11})
    fig, axis = plt.subplots(figsize=(8.2, 5.8), layout='constrained')
    labels = {'pd': 'seL4 PD', 'kvm': 'KVM', 'linuxu': 'Linuxu process'}
    colors = {'pd': '#2ca02c', 'kvm': '#1f77b4', 'linuxu': '#d95f02'}
    for backend in ('linuxu', 'kvm', 'pd'):
        selected = [r for r in rows if r['backend'] == backend]
        median = next(r['median_us'] for r in summaries if r['backend'] == backend)
        axis.plot([r['sample'] for r in selected], [r['latency_us'] for r in selected],
                  color=colors[backend], linewidth=1.6, label=f'{labels[backend]} (median {median:.1f} us)')
    axis.set(xlim=(1, 100), ylim=(0, max(r['latency_us'] for r in rows)*1.12),
             xticks=[1, 20, 40, 60, 80, 100], xlabel='Boot iteration', ylabel='Boot latency (us)',
             title='Unikraft boot latency on vb-105 (x86_64)\nPlatform C entry to application main')
    axis.grid(axis='y', alpha=.25)
    axis.legend(loc='best')
    fig.savefig(root/'ukf-linuxu-kvm-pd.png', dpi=180)
    fig.savefig(root/'ukf-linuxu-kvm-pd.svg')
    lines = ['# vb-105 Unikraft boot latency', '',
             '100 fresh logical boots per backend; no warmup/outlier samples removed. '
             'Both timestamps are captured in the receiver on CPU2. TSC is a timebase, not core cycles. '
             'The final timestamp is the first statement in application main, before allocator/RAMFS '
             'validation and reporting. Debug runs are excluded. Linux CPU2/4/8/10 nominal limits were '
             '4400000kHz and original policies restored; no physical-frequency probes.', '',
             '| Backend | Samples | Median us | p99 us | Min us | Max us |',
             '| --- | ---: | ---: | ---: | ---: | ---: |']
    for r in summaries:
        lines.append(f"| {labels[r['backend']]} | {r['count']} | {r['median_us']:.3f} | {r['p99_us']:.3f} | {r['min_us']:.3f} | {r['max_us']:.3f} |")
    lines += ['', 'The common interval starts at the first platform C entry: linuxu_start, carrels_boot, '
              'or KVM _ukplat_entry. KVM real/long-mode assembly startup precedes this timestamp. '
              'Linux fork/exec/ELF loading, seL4/Microkit system construction, and KVM VM creation/ELF '
              'loading are excluded. This is runtime initialization latency, not request-to-ready or '
              'whole sandbox creation time. In contrast, the older AArch64 VM reference started at '
              'VMM activation and ended at the system-off notification: the new x86 interval is '
              'explicitly standardized to in-image C entry/main and should not be overlaid on that '
              'different board or treated as its exact interval.', '',
              'PD uses 100 distinct preallocated PDs (one boot each), with separate8MiB heaps and '
              'report pages, descending priorities200..101 and full100ms scheduling contexts on CPU2. '
              'Each blocks after reporting, so boots do not overlap. The controller on CPU4 prints '
              'only after all boots complete. KVM creates a fresh VM/vCPU with8MiB RAM each iteration; '
              'Linuxu execs a fresh process with an8MiB heap. KVM RAM includes its image and boot '
              'structures, while native heaps are separate; this matches the old8MiB allocation '
              'convention, not identical available allocator capacity.', '',
              'All use buddy allocation, cooperative main-thread scheduling, VFS/RAMFS and CPU RNG; '
              'banners and live consoles are disabled and boot logs remain in a local buffer. '
              'No network/device service boot is included. Host demand paging, EPT population, TLS '
              'and IRQ/platform setup differ. PD memory is preallocated before execution; Linux '
              'backends may first-touch demand-backed memory inside the measured interval. These '
              'are properties of the measured configurations, not isolated transition costs.', '',
              'external_report_us is diagnostic only: Linuxu measures before fork to pipe receipt; '
              'KVM measures before first KVM_RUN to the completion I/O exit. Both include post-main '
              'validation/reporting and their intervals differ, so neither is part of the comparison plot.']
    (root/'RESULTS.md').write_text('\n'.join(lines)+'\n')
    hashes={str(path.relative_to(root)): hashlib.sha256(path.read_bytes()).hexdigest() for _, path in paths}
    (root/'raw-hashes.json').write_text(json.dumps(hashes, indent=2)+'\n')
    print('PASS: 300 fresh formal boots; 15 debug boots excluded; policy restoration and native/PD non-overlap checked')

if __name__ == '__main__':
    main()
