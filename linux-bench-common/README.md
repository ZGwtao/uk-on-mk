<!-- Copyright 2026, UNSW
     SPDX-License-Identifier: CC-BY-SA-4.0 -->

# Linux Signal versus KVM event delivery

These are x86-64 mechanism benchmarks for vb-105. `linux-signal-bench` and
`linux-kvm-bench` use this directory's **same compiled ordinary loop and event
handler**. They follow the AArch64 PD/libvmm experiment's journal, xorshift
workload, 64-step work units, zero/64-step handlers, one-outstanding latency
cases and open-loop 1k/10k/50k events/s cases. This is a synthetic LibOS-like
control-flow experiment, not a complete LibOS application.

The source and receiver are two pinned host threads on different physical
cores. Signal uses `pthread_kill(SIGUSR1)` (targeted Linux thread signal), an
alternate signal stack and normal `rt_sigreturn`. The source blocks SIGUSR1;
the receiver unblocks it after installing its handler. The handler performs no
allocation, locks or libc calls and uses lock-free C atomics. Standard signals
can coalesce: the shared journal preserves every published record. Nested
SIGUSR1 is automatically masked. The current workload never explicitly masks
interrupts in its ordinary computation.

KVM uses one bare-metal 64-bit vCPU with identity paging, a guest IDT and xAPIC.
The source calls `KVM_SIGNAL_MSI` for APIC ID0/vector64 while the receiver stays
in `KVM_RUN`. An in-kernel irqchip handles virtual interrupt delivery and EOI.
The guest preserves all GPRs, calls the common handler, writes APIC EOI and
returns with `iretq`. Common C is general-register-only and has no red zone;
FPU/SIMD guest state is not exercised. Unlike the libvmm comparison, there is
no userspace VMM notification relay. APICv/posted-interrupt/EOI acceleration
follows the host's KVM configuration. Do not presume every event forces a VM
exit, or treat this as an isolated measurement of VM-exit cost.

## Build and run

```sh
make -C linux-signal-bench
make -C linux-kvm-bench
```

Default binaries are statically linked with glibc for a Debian ramfs; gcc,
binutils, glibc development files and Linux KVM headers are build dependencies.
`LDFLAGS=` makes dynamic executables if a local environment lacks static libc.
Transfer all three directories together if rebuilding remotely.

Choose two allowed CPUs on separate physical cores; avoid SMT siblings. Check
`lscpu -e=CPU,CORE,SOCKET,ONLINE` and `/sys/devices/system/cpu/cpu*/topology/`.
Use the same pair and Linux boot for both backends. No CPU0/CPU1 assumption is
made. Normal Linux scheduling policy is retained; no root scheduling changes
or kernel module settings are made by the benchmark.

```sh
# CPU numbers here are examples; check vb-105 topology first.
./linux-signal-bench/signal-bench 0 2 20 32 1 > signal-smoke.log
./linux-kvm-bench/kvm-bench 0 2 20 32 1 > kvm-smoke.log
./linux-bench-common/run-pair.sh 0 2 ./linux-results
python3 linux-bench-common/analyze.py linux-results/*.log --output linux-results/analysis
```

Both executables accept:
`RECEIVER_CPU SOURCE_CPU [DURATION_MS=100] [SAMPLES=512] [REPEATS=3]`.
The paired script launches three separate processes per backend, alternating
order on the second round, with one repeat each. It records kernel, CPU
placement/topology, governors, KVM acceleration parameters and binary hashes.
It needs existing read/write access to `/dev/kvm`. It does not reboot, switch
GRUB entries, alter power state, load modules or invoke sudo. Repeated process
runs within one Linux boot are not independent reboot trials.

## Timing and validation

An invariant TSC is required. Both contexts use `lfence; rdtsc; lfence`; TSC
frequency is calibrated against CLOCK_MONOTONIC_RAW three times. TSC ticks are
not CPU core cycles. A 256-round shared-memory handshake estimates receiver
TSC offset from the narrowest host interval, with half-interval uncertainty.
Two pre-run rounds 50ms apart detect scaling/clock instability; a final round
checks drift over the experiment. This also applies to native Signal, so the
same method accounts for cross-core TSC skew. Corrected entry latency is
signed, can be slightly negative within clock uncertainty, and is never
silently clamped or overhead-subtracted. Guest service/return intervals use
only the receiver clock. Clock alignment is an estimate with a recorded bound;
sub-bound differences are not a performance conclusion.

The entry timestamp is after journal selection, immediately before common
handler computation. Publication-to-entry includes source syscall/injection
work and any host scheduling delay. Observed return is the first ordinary-loop
observation after handler completion, including a residual 64-step batch;
it is not a pure sigreturn/iret cost. Source-side progress snapshots bound the
measurement window even if the receiver is preempted. Rate cases do not wait
for acknowledgements; actual rates and source lateness are retained. Latency
cases wait for each observed resumption and then leave a 100us quiet gap.

Each repeat has warmup, baseline, two latency cases and six rate cases. All
events have sequence/payload/result/count/resumption validation, and a GF(2)
jump-ahead verifies the entire interrupted ordinary computation outside timing.
Only latency cases print every event; rate cases print a deterministic one-in16
sample, which can alias periodic effects. Per-case printing happens after
completion, and no timing output occurs in the receiver. A final exact
`DELIVERY|PASS: all sequences, payloads and resumptions verified` is mandatory.
Timeouts, clock instability, failed injection or inconsistent data produce
`DELIVERY|FAIL` and a nonzero process status.

Records retain the original experiment's `META`, `C`, `S` layouts. `C` is:
repeat,case,mode,requested_hz,handler_steps,start,end,work_units,published,
handled,resumed,callbacks,drain_ticks,stride. `S` is:
repeat,case,sequence,source_lateness,corrected_entry,service,observed_return,
relay(-1). All deltas are TSC ticks. `HOST`, `PATH`, `CLOCK`, `CLOCK_FINAL`
record additional configuration. The analyzer validates logs before writing
CSV and reports medians of per-case statistics.

## Local checks and limits

`make -C linux-kvm-bench check-guest` runs QEMU **TCG**: its Multiboot bootstrap
enters long mode and the guest handles 512 architectural APIC self-IPIs using
the production IDT/IRQ assembly/common handler. It checks payload/results at
both handler costs. This does not validate KVM ioctls, remote CPU features,
MSI injection, VM scheduling or hardware performance. The build machine has
no `/dev/kvm`; end-to-end KVM correctness remains to be checked on vb-105.
Native Signal has a full-size local run; those host measurements are not
vb-105 results. Local logs are under `plot/2026-12-13-linux-delivery/`.

These Linux results must be compared on the same x86 host/configuration.
Absolute MaaXBoard-versus-vb-105 latency is not a controlled comparison.
