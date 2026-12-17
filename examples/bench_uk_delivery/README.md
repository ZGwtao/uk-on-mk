<!-- Copyright 2026, UNSW; SPDX-License-Identifier: CC-BY-SA-4.0 -->
# Preemptive Unikraft delivery: PD versus AArch64 VM

This example boots real Unikraft in a dual-TCB Carrels PD or a libvmm single-vCPU
VM. Both run the same application, allocator, RAMFS workload and event logic.
The scheduler remains cooperative: IRQ top halves preempt, bottom halves run in
ordinary Unikraft worker context. Main yields every 16 completed work units.

Build inside the Carrels Nix development shell, with prebuilt matching SDKs:

```
nix develop /path/to/carrels --command examples/bench_uk_delivery/build.sh
```

The script rebuilds this checkout's Microkit tool/runtime without updating any
submodule. Configurations are separated by board/config/backend. QEMU uses
GICv2; MaaXBoard explicitly disables that platform default and uses only GICv3.
The VM receives a generated DTB and a bootinfo-populated Unikraft ELF image;
its stage-1 MMU/caches are enabled. PD uses a 64MiB mapped heap; VM has 128MiB RAM.

Validate both QEMU backends:

```
python3 examples/bench_uk_delivery/run_qemu.py --backend pd --log /tmp/uk-pd.log
python3 examples/bench_uk_delivery/run_qemu.py --backend vm --log /tmp/uk-vm.log
```

`run_board.sh OUTPUT_DIR` runs MaaXBoard debug checks, then three independent
benchmark boots per backend, alternating order. Set MACHINE_QUEUE and
MACHINE_QUEUE_SYSTEM to override the queue executable/system. Kernel config,
Monitor configuration and default FPU policy are preserved. Performance uses
smp-benchmark; QEMU timings and debug timings are excluded.

Before timing, external events verify nested masking, pending replay without
an ordinary yield and idle wakeup. PD also checks preservation of eight IPC
message registers. Every timed event must preserve its payload and complete its
upper half, ordinary resumption and bottom half. The compute checksum is checked
using a GF(2) jump-ahead calculation; allocation/file operations validate data.

Workloads:64-step integer computation;256-byte allocation/write/check/free;
256-byte RAMFS pwrite/pread/check. Every event bottom half also allocates,
checks and frees128 bytes. Offered rates are1/10/50k events/s, handlers have0/64
extra integer steps. Low-load latency waits for each event's ordinary resumption;
rate mode is open-loop and reports actual arrival rate, lateness and drain.

Raw records: META describes the build/counter; W associates a case with workload
and verified bottom count; C contains timing/count/progress; S contains sampled
upper-half entry/service/resumption and VMM relay deltas; B records bottom start
and completion from publication. At high rates sampling stride is16; throughput
and correctness checks cover every event. CNTFRQ converts physical-counter ticks
to time; these are not CPU core cycles. No timing overhead is subtracted.

```
python3 examples/bench_uk_delivery/analyze.py --output plot/RESULT_DIR \
    plot/RESULT_DIR/maaxboard-*-benchmark-*.log
```

The plot always uses0–100% for throughput retention. Summaries first take the
median within each boot, then the median across boots; error bars show the range
of boot medians. Different platform clocks, heap layouts, IRQ masking and IRQ
prologues remain part of the configurations being compared. This synthetic
LibOS workload does not establish network-stack or full-application performance.

Fixed stride16 latency samples can alias the16-unit cooperative yield cadence.
Use `audit_latency.sh OUTPUT_DIR` for supplementary all-event quantiles. It copies
frozen receiver ELFs and adds only source-side sorting after each timed case;
primary throughput and event counts already cover all events. `Q` records export
p50/p99 bounding order statistics and maxima over the complete journal. Low-load
Q values are checked against all raw samples. Full-stat builds use separate
`*-fullstats` directories and are not pooled into primary throughput statistics.
Pass their logs with `--audit-logs` after the primary logs to generate
`LATENCY_AUDIT.md`. `AUDIT_BUILD_ONLY=1 AUDIT_BOARD=qemu_virt_aarch64
AUDIT_CONFIG=smp-debug` builds audit images for QEMU; run_qemu.py accepts an
explicit `--image` path for these variants.

For real Unikraft PD versus Linux KVM on x86, see [x86/README.md](x86/README.md).
