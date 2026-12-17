# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Validate and compare real Unikraft PD and Linux KVM on the same x86 cores."""
import argparse
import csv
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import statistics

spec = importlib.util.spec_from_file_location('uk_analysis', Path(__file__).resolve().parents[1]/'analyze.py')
common = importlib.util.module_from_spec(spec)
spec.loader.exec_module(common)


def signed(value):
    return value - (1 << 64) if value >= 1 << 63 else value


def clocks(path, hz):
    text = path.read_text()
    assert 'TRACE,' not in text, 'single-step tracing is excluded from performance logs'
    records = [list(map(int, line.split(',')[1:])) for line in text.splitlines()
               if line.startswith('XCLOCK,')]
    assert len(records) == 2 and [r[0] for r in records] == [1, 2]
    first, last = records
    drift = signed(last[1]) - signed(first[1])
    assert drift == signed(last[3])
    assert abs(drift) <= (first[2] + last[2])/2 + hz/1e6
    return dict(log=path.name, initial_offset_ticks=signed(first[1]), final_offset_ticks=signed(last[1]),
                initial_roundtrip_ticks=first[2], final_roundtrip_ticks=last[2],
                drift_ticks=drift, drift_ns=drift*1e9/hz)


def frequency(path):
    meta, cases = common.load(path)
    clock = clocks(path, meta['frequency'])
    lines = path.read_text().splitlines()
    fm = next(line.split(',') for line in lines if line.startswith('FMETA,'))
    assert len(fm) == 12
    supported, width, nominal, apic, hwp, enabled, request, ctl, status, misc = map(int, fm[2:])
    assert supported and apic == 4
    selected = {(case['repeat'], case['case']): case for case in cases if case['mode'] == 0}
    raw = [list(map(int, line.split(',')[1:])) for line in lines if line.startswith('F,')]
    assert len(raw) == len(selected) == 3*meta['repeats']
    rows = []
    for record in raw:
        assert len(record) == 20
        repeat, case = record[:2]
        baseline = selected[repeat, case]
        before, after = record[2:11], record[11:20]
        dt = (after[0] + after[1] - before[0] - before[1])/2
        elapsed = dt/meta['frequency']
        aperf = (after[2] - before[2]) % (1 << 64)
        mperf = (after[3] - before[3]) % (1 << 64)
        cycles = (after[4] - before[4]) % (1 << width)
        reference = (after[5] - before[5]) % (1 << width)
        progress = after[6] - before[6]
        assert min(elapsed, aperf, mperf, cycles, reference, progress) > 0
        bracket = max(before[1]-before[0], after[1]-after[0])/dt
        assert bracket < .01
        active = meta['frequency']*cycles/reference/1e9
        assert .95 < reference/dt < 1.05 and .95 < mperf/dt < 1.05
        assert .98 < aperf/cycles < 1.02
        enabled_ns, running_ns = after[7]-before[7], after[8]-before[8]
        if enabled_ns:
            assert .99 <= running_ns/enabled_ns <= 1.001
        rows.append(dict(log=path.name, backend=meta['backend'], workload=common.WORKLOADS[baseline['workload']],
                         repeat=repeat, case=case, apic=apic, active_ghz=active,
                         effective_ghz=cycles/elapsed/1e9, cycles=cycles, reference=reference,
                         aperf=aperf, mperf=mperf, elapsed_s=elapsed, progress=progress,
                         reference_duty=reference/dt, bracket_fraction=bracket,
                         perf_enabled_ns=enabled_ns, perf_running_ns=running_ns,
                         tsc_hz=meta['frequency'], nominal_hz=nominal, hwp_request=request))
    return rows, clock


def write_csv(path, rows):
    with path.open('w') as stream:
        writer = csv.DictWriter(stream, rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)


def report(rows, freq, output):
    if any(r['backend'] == 'libvmm' for r in rows):
        return report_threeway(rows, output)
    middle, select = common.middle, common.select
    lines = ['# vb-105: real Unikraft PD versus real Unikraft KVM', '',
             'Receiver CPU2 (physical APIC4), source CPU4 (physical APIC8). Each backend has three '
             'independent boots/process starts and three repetitions per workload per start. '
             'Tables use the median of start medians. PD uses smp-benchmark; KVM runs under Debian Linux '
             'with the in-kernel irqchip and KVM_SIGNAL_MSI, vector64, one vCPU (virtual APIC0). '
             'The same Unikraft revision, application, allocator and RAMFS are used. '
             'All-event Q quantiles are used for latency, including high-rate tails. '
             'The linked231-byte top_half function is byte-identical in both measured receivers.', '',
             '| Backend | Frequency windows | Active GHz median | Min | Max |',
             '| --- | ---: | ---: | ---: | ---: |']
    for backend in ('pd', 'kvm'):
        values = [row['active_ghz'] for row in freq if row['backend'] == backend]
        lines.append(f'| {backend} | {len(values)} | {statistics.median(values):.6f} | {min(values):.6f} | {max(values):.6f} |')
    lines += ['', 'Frequency is measured with real core/reference counters, cross-checked against APERF; '
              'TSC is a timebase, not a core-cycle count; seL4 BootInfo MHz quantization also affects its converted GHz. '
              'Linux CPU2/4 and their SMT siblings8/10 '
              'were clamped at nominal4.4GHz; all original policy settings were restored. '
              'Frequency probes use separate profiling builds and are excluded from timing results.', '',
              '| Workload | Backend | Baseline units/s | Entry p50 us | Entry p99 us | Bottom completion p50 us |',
              '| --- | --- | ---: | ---: | ---: | ---: |']
    for workload in common.WORKLOADS.values():
        for backend in ('pd', 'kvm'):
            baseline = select(rows, backend, workload, 0)
            latency = select(rows, backend, workload, 1, 0)
            lines.append(f'| {workload} | {backend} | {middle(baseline, "work_units_s"):.0f} | '
                         f'{middle(latency, "entry_p50_us"):.3f} | {middle(latency, "entry_p99_us"):.3f} | '
                         f'{middle(latency, "bottom_end_p50_us"):.3f} |')
    lines += ['', '| Workload | PD units/s at50k | KVM units/s at50k | PD/KVM % |',
              '| --- | ---: | ---: | ---: |']
    for workload in common.WORKLOADS.values():
        pd = middle(select(rows, 'pd', workload, 2, 0, 50000), 'work_units_s')
        kvm = middle(select(rows, 'kvm', workload, 2, 0, 50000), 'work_units_s')
        lines.append(f'| {workload} | {pd:.0f} | {kvm:.0f} | {100*pd/kvm:.3f} |')
    lines += ['', 'The50k absolute table uses zero extra upper-half steps. Retention measures the cost '
              'relative to each platform baseline; it is not the ranking of absolute loaded throughput.']
    lines += ['', '| Workload | Extra upper steps | Events/s | PD retained % | KVM retained % | PD entry p99 us | KVM entry p99 us | PD bottom p99 us | KVM bottom p99 us |',
              '| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |']
    for workload in common.WORKLOADS.values():
        for work in (0, 64):
            for rate in (1000, 10000, 50000):
                pd = select(rows, 'pd', workload, 2, work, rate)
                kvm = select(rows, 'kvm', workload, 2, work, rate)
                values = [middle(group, metric) for metric in ('retained_pct', 'entry_p99_us', 'bottom_end_p99_us')
                          for group in (pd, kvm)]
                lines.append(f'| {workload} | {work} | {rate} | '+' | '.join(f'{value:.3f}' for value in values)+' |')
    lines += ['', 'Each compute unit performs64 xorshift steps. Allocation units allocate/write/check/free256 bytes. '
              'RAMFS units pwrite/pread/check256 bytes. Each event bottom half allocates/write/check/frees128 bytes. '
              'Main yields every16 units. Both upper halves process the same journal and computation. '
              'Each backend is normalized to its own no-event baseline for the same workload and repetition.', '',
              'This compares complete platform configurations, not an isolated context-switch instruction. '
              'PD has a64MiB explicit heap; KVM has128MiB RAM including image and heap. '
              'IRQ save/restore, scheduler polling, platform clocks, native interrupt prologue, '
              'seL4 IPC dispatch, address translation and host kernel policy differ. '
              'The existing seL4 kernel uses SKIM_WINDOW=1 and IBRS_NONE; Linux retains its boot mitigation policy. '
              'KVMEXITS counts userspace KVM_RUN exits only; zero timed exits does not imply zero hardware VM exits. '
              'Entry latency starts at journal publication before the doorbell syscall; observed return includes '
              'the interrupted ordinary operation. Bottom latency includes cooperative scheduling and queueing. '
              'No timestamp overhead is subtracted. All event counts, payloads, resumed computation and bottom completions '
              'are checked. This synthetic workload does not establish network or full-application performance.', '']
    (output/'RESULTS.md').write_text('\n'.join(lines))


def report_threeway(rows, output):
    middle, select = common.middle, common.select
    backends = tuple(b for b in ('pd', 'linuxu', 'kvm', 'kvm-noapicv', 'libvmm')
                     if any(row['backend'] == b for row in rows))
    lines = ['# vb-105: Unikraft PD, Linux process Signal, KVM (APICv on/off) and libvmm'
             if 'linuxu' in backends else '# vb-105: Unikraft PD, Linux KVM (APICv on/off) and libvmm'
             if 'kvm-noapicv' in backends else '# vb-105: Unikraft PD, Linux KVM and libvmm', '',
             'Three independent starts per backend, three repetitions per workload/start. '
             'Receiver CPU2, source CPU4. Medians are medians of start medians; error bars span those start medians. '
             'All event counts and payloads, ordinary resumptions and bottom completions pass. '
             'Full-journal Q quantiles determine latency.', '',
             'libvmm runs exactly the KVM guest ELF, with the same128MiB guest RAM. '
             'A benchmark-local boot adapter initializes the native64-bit entry state and multiboot data. '
             'Its limited x2APIC MSR adapter delegates the required SVR/EOI operations to libvmm software LAPIC. '
             'External notifications inject IOAPIC pin0/vector64 through virq_inject; EOI causes a VMM exit. '
             'This backend does not use APICv. Linux KVM uses its in-kernel irqchip; APICv state is distinguished in the backend label. '
             'Both execute the same ELF but retain their monitor-specific virtual CPU feature policies. '
             'The configurations therefore differ in interrupt virtualization, not application event logic.', '',
             'Existing PD measurements are retained unchanged. seL4 frequency is treated as fixed per user instruction; '
             'no new frequency probe is run. Existing physical measurements were approximately4.38977GHz; '
             'Linux frequency was matched and restored. Each libvmm run independently validates TSC offset/drift. '
             'libvmm uses the standard x86_64_generic_vtx smp-benchmark SDK; previous PD results use '
             'x86_64_generic smp-benchmark. The VT-x kernel feature difference is part of these platform configurations.', '',
             '| Workload | Backend | Baseline units/s | Entry p50 us | Entry p99 us | Bottom p50 us |',
             '| --- | --- | ---: | ---: | ---: | ---: |']
    for workload in common.WORKLOADS.values():
        for backend in backends:
            base = select(rows, backend, workload, 0)
            latency = select(rows, backend, workload, 1)
            lines.append(f'| {workload} | {backend} | {middle(base, "work_units_s"):.0f} | '
                         f'{middle(latency, "entry_p50_us"):.3f} | {middle(latency, "entry_p99_us"):.3f} | '
                         f'{middle(latency, "bottom_end_p50_us"):.3f} |')
    lines += ['', '| Workload | Upper steps | Events/s | '+' | '.join(b+' retained %' for b in backends)+' |',
              '| --- | ---: | ---: | '+' | '.join('---:' for b in backends)+' |']
    for workload in common.WORKLOADS.values():
        for work in (0, 64):
            for rate in (1000, 10000, 50000):
                values = [middle(select(rows, backend, workload, 2, work, rate), 'retained_pct') for backend in backends]
                lines.append(f'| {workload} | {work} | {rate} | '+' | '.join(f'{v:.3f}' for v in values)+' |')
    lines += ['', '| Workload | '+' | '.join(b+' units/s at50k' for b in backends)+' |',
              '| --- | '+' | '.join('---:' for b in backends)+' |']
    for workload in common.WORKLOADS.values():
        values = [middle(select(rows, backend, workload, 2, 0, 50000), 'work_units_s') for backend in backends]
        lines.append(f'| {workload} | '+' | '.join(f'{v:.0f}' for v in values)+' |')
    lines += ['', 'The50k absolute table uses zero extra upper-half steps. Each backend is normalized to '
              'its own same-workload, same-repeat baseline. Main yields every16 work units. '
              'A compute unit is64 dependent xorshift steps; alloc checks256 allocated bytes; '
              'RAMFS performs256-byte pwrite/pread/check. Each bottom half allocates/checks/frees128 bytes.', '',
              'This compares complete platform configurations. PD has a64MiB explicit heap; both VMs have '
              '128MiB RAM including image/heap. Clocks, IRQ masking, polling and address translation differ. '
              'Publication-to-entry includes source signaling, VMM/runtime dispatch and common bookkeeping. '
              'Bottom completion includes cooperative scheduling and queueing. No timestamp cost is subtracted. '
              'High-rate raw stride16 samples are retained but do not determine tails. '
              'All-event entry and bottom p99 values are in summary.csv. '
              'These synthetic workloads do not establish full-application or networking performance.', '']
    (output/'RESULTS.md').write_text('\n'.join(lines))


def plots(rows, output):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    styles = [(b, c) for b, c in (('pd', '#276fbf'), ('linuxu', '#ca5050'), ('kvm', '#d95f02'), ('kvm-noapicv', '#9348b8'), ('libvmm', '#218c47'))
              if any(row['backend'] == b for row in rows)]
    labels = {'pd': 'PD', 'linuxu': 'Linux process Signal', 'kvm': 'KVM APICv on', 'kvm-noapicv': 'KVM APICv off',
              'libvmm': 'libvmm software LAPIC'}
    comparison = ' / '.join(labels[b] for b, _ in styles)
    plt.rcParams.update({'font.family': 'sans-serif', 'font.size': 9})
    fig, axes = plt.subplots(2, 3, figsize=(13, 7), layout='constrained')
    for column, workload in enumerate(common.WORKLOADS.values()):
        for backend, color in styles:
            for axis, work in zip(axes[:, column], (0, 64)):
                x, y, low, high = [], [], [], []
                for rate in (1000, 10000, 50000):
                    selected = common.select(rows, backend, workload, 2, work, rate)
                    values = common.boot_values(selected, 'retained_pct')
                    centre = statistics.median(values)
                    x.append(common.middle(selected, 'actual_hz'))
                    y.append(centre)
                    low.append(centre-min(values))
                    high.append(max(values)-centre)
                axis.errorbar(x, y, yerr=[low, high], marker='o', capsize=3, label=labels[backend], color=color)
                axis.set(xscale='log', ylim=(0, 105), yticks=[0, 25, 50, 75, 100],
                         xlabel='Actual events/s', ylabel='Retained throughput (%)',
                         title=f'{workload}, {work} extra upper-half steps')
                axis.grid(alpha=.25)
                axis.legend()
    fig.suptitle(f'vb-105 / real Unikraft / {comparison}\n'
                 'Median of start medians; bars show start-median range; full event counts')
    fig.savefig(output/'throughput.png', dpi=180)
    fig.savefig(output/'throughput.svg')
    fig, axes = plt.subplots(1, 3, figsize=(13, 4), layout='constrained')
    for axis, workload in zip(axes, common.WORKLOADS.values()):
        groups = [(backend, mode, rate) for backend, _ in styles for mode, rate in ((0, 0), (2, 50000))]
        for index, (backend, mode, rate) in enumerate(groups):
            selected = common.select(rows, backend, workload, mode, 0, rate)
            values = [v/1e6 for v in common.boot_values(selected, 'work_units_s')]
            centre = statistics.median(values)
            color = dict(styles)[backend]
            axis.bar(index, centre, color=color, alpha=.5 if mode == 0 else 1,
                     yerr=[[centre-min(values)], [max(values)-centre]], capsize=3)
        axis.set(xticks=range(len(groups)),
                 xticklabels=[f'{b.upper()} {"base" if m == 0 else "50k"}' for b, m, _ in groups],
                 ylim=(0, None), ylabel='Million work units/s', title=workload)
        axis.tick_params(axis='x', labelsize=7, labelrotation=25)
        axis.grid(axis='y', alpha=.25)
    fig.suptitle(f'vb-105 / Unikraft / {comparison} / absolute throughput /50k events/s / zero extra upper-half steps')
    fig.savefig(output/'absolute-throughput.png', dpi=180)
    fig.savefig(output/'absolute-throughput.svg')
    fig, axes = plt.subplots(2, 3, figsize=(25, 11) if len(styles) >= 5 else (22, 10) if len(styles) >= 4 else ((20, 9) if len(styles) == 3 else (16, 8)), layout='constrained')
    for column, workload in enumerate(common.WORKLOADS.values()):
        for axis, work in zip(axes[:, column], (0, 64)):
            maximum = 0
            width = .78/len(styles)
            for backend_index, (backend, color) in enumerate(styles):
                shift = (backend_index-(len(styles)-1)/2)*width
                for index, rate in enumerate((0, 1000, 10000, 50000)):
                    mode = 0 if rate == 0 else 2
                    selected = common.select(rows, backend, workload, mode, work if rate else 0, rate)
                    values = [v/1e6 for v in common.boot_values(selected, 'work_units_s')]
                    centre = statistics.median(values)
                    retention = common.middle(selected, 'retained_pct')
                    axis.bar(index+shift, centre, width=width*.94, color=color,
                             alpha=.5 if rate == 0 else 1,
                             yerr=[[centre-min(values)], [max(values)-centre]], capsize=3,
                             label=labels[backend] if index == 1 else None)
                    label = '100' if abs(retention-100) < .05 else f'{retention:.1f}'
                    axis.annotate(label, (index+shift, max(values)),
                                  xytext=(0, 5), textcoords='offset points', ha='center', fontsize=6.5 if len(styles) >= 5 else 7 if len(styles) >= 4 else 8)
                    maximum = max(maximum, max(values))
            axis.set(xticks=range(4), xticklabels=['Baseline', '1k', '10k', '50k'],
                     ylim=(0, maximum*1.17), xlabel='Offered events/s', ylabel='Million work units/s',
                     title=f'{workload}, {work} extra upper-half steps')
            axis.grid(axis='y', alpha=.25)
            axis.set_axisbelow(True)
    handles, labels = axes[0, 0].get_legend_handles_labels()
    fig.legend(handles, labels, loc='outside lower center', ncol=len(styles))
    fig.suptitle(f'vb-105 / Unikraft {comparison}: absolute throughput and relative retention\n'
                 'Bar height: absolute throughput; labels: % of own baseline; error bars: range of start medians')
    fig.savefig(output/'combined-throughput.png', dpi=180)
    fig.savefig(output/'combined-throughput.svg')



def validate_apicv(paths, output):
    directories = {p.parent for p in paths}
    assert len(directories) == 1
    directory = directories.pop()
    for category in ('module', 'policies'):
        assert json.loads((directory/f'original-{category}.json').read_text()) == json.loads(
            (directory/f'restored-{category}.json').read_text())
    applied = json.loads((directory/'applied-policies.json').read_text())
    assert all(p['scaling_min_freq'] == p['scaling_max_freq'] == '4400000' for p in applied.values())
    original = json.loads((directory/'original-module.json').read_text())
    assert (directory/'PASS').exists()
    for path in paths:
        state = 'on' if 'kvm-on-' in path.name else 'off'
        before = json.loads(path.with_name(path.stem+'-module-before.json').read_text())
        after = json.loads(path.with_name(path.stem+'-module-after.json').read_text())
        assert before == after
        assert {k: v for k, v in before.items() if k != 'enable_apicv'} == {
            k: v for k, v in original.items() if k != 'enable_apicv'}
        assert (before['enable_apicv'].lower() in ('y', '1')) == (state == 'on')
    diagnostics = []
    for state in ('on', 'off'):
        path = directory/f'audit-{state}-1.log'
        meta, cases = common.load(path)
        assert len(cases) == 81 and 'EXPERIMENT,diagnostic-stats' in path.read_text()
        for line in path.read_text().splitlines():
            if line.startswith('KVMSTAT,'):
                _, scope, name, value, exponent, flags = line.split(',')
                diagnostics.append(dict(apicv=state, scope=scope, counter=name, value=int(value),
                                        exponent=int(exponent), flags=int(flags)))
    write_csv(output/'kernel-statistics.csv', diagnostics)
    return diagnostics


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('campaign', type=Path)
    parser.add_argument('--kvm-on-logs', type=Path, nargs='+')
    parser.add_argument('--kvm-off-logs', type=Path, nargs='+')
    parser.add_argument('--linuxu-logs', type=Path, nargs='+')
    parser.add_argument('--libvmm-logs', type=Path, nargs='+')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    root = args.campaign.resolve()
    paths = [root/'pd-output'/f'pd-{i}.log' for i in (1, 2, 3)]
    paths += ([p.resolve() for p in args.kvm_on_logs] if args.kvm_on_logs else
              [root/'linux-final-output'/f'kvm-{i}.log' for i in (1, 2, 3)])
    if args.kvm_off_logs:
        assert args.kvm_on_logs and len(args.kvm_on_logs) == len(args.kvm_off_logs) == 3
        paths += [p.resolve() for p in args.kvm_off_logs]
    if args.libvmm_logs:
        assert len(args.libvmm_logs) == 3
        paths += [p.resolve() for p in args.libvmm_logs]
    if args.linuxu_logs:
        assert len(args.linuxu_logs) == 3
        paths += [p.resolve() for p in args.linuxu_logs]
        directory = args.linuxu_logs[0].resolve().parent
        assert (directory/'PASS').exists()
        assert json.loads((directory/'original-policies.json').read_text()) == json.loads(
            (directory/'restored-policies.json').read_text())
    output = (args.output or root).resolve()
    output.mkdir(parents=True, exist_ok=True)
    rows, timing_clocks = [], []
    for path in paths:
        meta, cases = common.load(path)
        assert meta['board'] == 'vb105-x86' and meta['repeats'] == 3
        assert meta['config'] == ('smp-benchmark' if meta['backend'] in ('pd', 'libvmm') else
                                  'linux-signal' if meta['backend'] == 'linuxu' else 'linux-kvm')
        assert all(case['quantiles'] or not case['published'] for case in cases)
        assert all(case['callbacks'] == 0 for case in cases if case['mode'] == 0)
        timing_clocks.append(clocks(path, meta['frequency']))
        if args.kvm_off_logs and path in [p.resolve() for p in args.kvm_off_logs]:
            assert 'APICV,0' in path.read_text() and 'EXPERIMENT,formal' in path.read_text()
            meta['backend'] = 'kvm-noapicv'
        elif args.kvm_on_logs and path in [p.resolve() for p in args.kvm_on_logs]:
            assert 'APICV,1' in path.read_text() and 'EXPERIMENT,formal' in path.read_text()
        rows.extend(common.summarise(path, meta, cases))
    frequency_paths = [root/'pd-output'/'pd-frequency.log']
    frequency_paths += [root/'linux-final-output'/f'kvm-frequency-{stage}.log' for stage in ('before', 'after')]
    frequencies = []
    for path in frequency_paths:
        current, clock = frequency(path)
        frequencies.extend(current)
        timing_clocks.append(clock)
    target = statistics.median(row['active_ghz'] for row in frequencies if row['backend'] == 'pd')
    assert all(abs(row['active_ghz']/target-1) < .005 for row in frequencies), 'frequency mismatch above0.5%'
    original = json.loads((root/'linux-final-output'/'original-policies.json').read_text())
    restored = json.loads((root/'linux-final-output'/'restored-policies.json').read_text())
    assert original == restored
    write_csv(output/'summary.csv', rows)
    write_csv(output/'frequency.csv', frequencies)
    write_csv(output/'clocks.csv', timing_clocks)
    report(rows, frequencies, output)
    if args.kvm_off_logs:
        directory = args.kvm_off_logs[0].resolve().parent
        hashes = json.loads((directory/'binaries.json').read_text())
        for name in ('guest.elf', 'kvm-uk-bench'):
            assert hashes[name] == hashlib.sha256((root/'linux-native-binaries'/name).read_bytes()).hexdigest()
        diagnostics = validate_apicv([p.resolve() for p in args.kvm_on_logs+args.kvm_off_logs], output)
        report_path = output/'RESULTS.md'
        with report_path.open('a') as stream:
            stream.write('\nFresh KVM APICv on/off controls use the identical original launcher and guest ELF, '
                         'alternating three starts per mode in one Linux boot. Older KVM performance runs '
                         'are preserved but excluded here. CPU2/4 and SMT siblings8/10 use nominal4.4GHz '
                         'limits; original module parameters and CPU policies are verified restored. '
                         'No new physical-frequency probe was run. APICv off retains the KVM in-kernel LAPIC.\n\n'
                         '| APICv | Kernel vCPU exits (separate diagnostic run) |\n| --- | ---: |\n')
            for row in diagnostics:
                if row['scope'] == 'vcpu' and row['counter'] == 'exits':
                    stream.write(f"| {row['apicv']} | {row['value']} |\n")
            stream.write('\nCounters include boot, warmup and all81 cases; they are not per-event costs. '
                         'Diagnostic runs are excluded from all performance plots. KVMEXITS in raw logs '
                         'counts userspace returns only, whereas these counters include kernel-handled exits.\n')
    if args.linuxu_logs:
        with (output/'RESULTS.md').open('a') as stream:
            stream.write('\nLinux process Signal runs a platform-specific static Unikraft ELF with its own '
                         '64MiB buddy heap, RAMFS and cooperative scheduler; no glibc is linked into the receiver. '
                         'SIGUSR1 on sigaltstack executes the same source-level top half and rt_sigreturn '
                         'resumes computation. kill publishes the doorbell from a separate process on CPU4. '
                         'IRQ save/restore uses actual rt_sigprocmask and TLS switching uses arch_prctl. '
                         'These host syscalls, scheduler polling and Linux clock syscalls affect the no-event '
                         'baseline: this is a complete hosted configuration, not an isolated Signal cost. '
                         'The source-level workload is shared, but the Linuxu ELF differs from the VM ELF. '
                         'One native27-case debug start is excluded; three81-case formal starts are included.\n')
    plots(rows, output)
    (output/'raw-hashes.json').write_text(json.dumps({os.path.relpath(p, output): hashlib.sha256(p.read_bytes()).hexdigest()
                                                 for p in paths+frequency_paths}, indent=2)+'\n')
    print(f'PASS: {len(rows)} formal cases, {sum(row["events"] for row in rows)} events; '
          'existing PD/KVM frequency checks passed; no new physical-frequency probe')


if __name__ == '__main__':
    main()
