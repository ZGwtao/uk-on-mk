<!-- Copyright 2026, UNSW
     SPDX-License-Identifier: CC-BY-SA-4.0 -->

# PD versus libvmm event delivery

This is the first mechanism experiment: AArch64 QEMU for correctness, MaaXBoard
for performance. It compares the existing preemptive PD prototype against a
minimal libvmm guest taking architectural virtual IRQs. It does not run Linux
or a LibOS application. [DESIGN.md](DESIGN.md) defines the measurement boundaries.

The temporary `dep/libvmm` submodule was cloned from Carrels at
`8a1d235e1f9e9a05f41bae3a972dc41d03604486`; its sDDF dependency is pinned at
`1fb88897e84f3634e701c6e4a9fc9fe689ac7fbd`. Neither dependency source was changed.
No commits were made.

## Topology and timing

Both receivers use CPU 0; the synthetic event source runs on CPU 1. PD event
TCB/VMM priority is 100, ordinary PD TCB/vCPU priority is 80. Full SCs use
1000/1000 us. All three backends use the same board/configuration/kernel image.

A shared sequence-numbered journal preserves events when notifications/IRQs
coalesce. The source publishes a payload before its Notification. PD enters the
priority-100 callback; VM enters the VMM callback and then uses libvmm to inject
SPI 40. The guest enables its stage-1 MMU, write-back shareable RAM/cache and
GICv2 (QEMU) or GICv3 (MaaXBoard), saves all GPRs in an exception frame, executes the
common C handler, EOIs and returns with eret. The VMM rechecks the journal after
IRQ maintenance to avoid stranding a completion that arrived while an LR was
pending. There is no guest Linux, device passthrough or independent scheduler.

`BACKEND=lr` keeps the same guest and hardware delivery path, but replaces
libvmm's generic runtime IRQ routing, pending queue and free-LR search with a
single fixed SPI 40 in LR0. It tracks LR ownership until EOI maintenance; shared
journal completion alone does not make the LR reusable. Maintenance rechecks
the journal before replying. Generic libvmm still handles guest setup and other
faults. This specialised mode requires one vCPU, one permanently enabled IRQ,
and no guest runtime changes to interrupt routing, masking or priority.

Both VM modes call `microkit_vcpu_arm_inject_irq`; both retain guest exception
entry, EOI and a VGIC maintenance fault. The new mode measures software VGIC
bookkeeping overhead. It is not GICv4 direct injection and removes no hardware
VM transitions.

`work.c` is compiled identically for PD and guest. One ordinary work unit is
64 xorshift steps, followed by bookkeeping. Handler work is either zero or 64
steps; zero still includes journal/instrumentation overhead. All timestamps use
CNTPCT, with CNTFRQ recorded in each log; these are counter ticks, not CPU cycles.
The per-event entry timestamp is immediately before handler computation, after
journal selection/bookkeeping; it is not a timestamp at the first vector or
callback instruction. The source samples ordinary progress at timed-window
boundaries independently of whether the target is currently preempted. Checksums of the entire ordinary
calculation are verified outside the measured window using a GF(2) jump-ahead.

Each repeat has a warmup, a no-event baseline, and for each handler cost:

* Low-load latency: 32 debug / 512 benchmark events, one outstanding event and
  a 100-us quiet gap. Record publication-to-common-handler-entry, handler duration,
  and first ordinary-loop observation after completion. The latter includes the
  residual 64-step batch and instrumentation, not only architectural return cost.
* Open-loop rates 1k, 10k and 50k events/s, with no per-event acknowledgement wait.
  Window length is 20 ms debug / 100 ms benchmark. Record all completion counts,
  ordinary work, actual window length, callbacks, source lateness and drain time.
  Arrival spacing is quantised to physical-counter ticks. A slow source can
  overrun its requested window; analysis reports actual rate instead of assuming
  the requested rate was reached.

Debug has one repeat; benchmark has three within one boot. Backend images boot
separately, so repeated samples are not independent reboot trials. Full latency
samples are printed for the low-load cases; open-loop latency samples use a
predeclared deterministic one-in-16 stride. Those sparse samples can alias periodic
behaviour and should not be used for strong extreme-tail claims. Throughput and
sequence/payload/computation checks cover all events. No printing occurs in timed
receiver work. Benchmark output is polled directly through the source's UART
mapping because smp-benchmark disables kernel DebugPutChar.

## Build

Enter the Carrels development environment, for example:

```sh
nix develop /path/to/carrels
export MICROKIT_SDK="$PWD/dep/microkit/release/microkit-sdk-2.3.0-dev"
make -C examples/bench_delivery BACKEND=pd MICROKIT_BOARD=qemu_virt_aarch64 all
make -C examples/bench_delivery BACKEND=vm MICROKIT_BOARD=qemu_virt_aarch64 all
```

The current workspace SDK already has rebuilt libmicrokit/Monitor artifacts for
qemu_virt_aarch64/smp-debug and maaxboard/{smp-debug,smp-benchmark}. For a clean
SDK, build the modified Microkit checkout with the matching Carrels seL4 source:

```sh
cd dep/microkit
python build_sdk.py --sel4=/path/to/carrels/dep/sel4 \
    --boards=qemu_virt_aarch64,maaxboard --configs=smp-debug,smp-benchmark \
    --skip-docs --skip-tar
cargo build -p microkit-tool
```

`MICROKIT_TOOL` defaults to this checkout's debug Microkit executable. The SDK's
headers, runtime, Monitor and tool must match. VM builds use the pinned sDDF's
custom libc; integer-only printf and an isolated architecture compatibility
header accommodate this checkpoint. Its hand-written libc assembly may use
NEON under the unchanged default FPU policy; common benchmark C/guest IRQ code
is compiled general-register-only.

Build directories separate board/config/backend. To vary
`BENCH_DURATION_MS`, `BENCH_SAMPLES` or `BENCH_REPEATS`, pass them to make; a flag
stamp forces application objects to rebuild. Build and run on QEMU:

```sh
python examples/bench_delivery/run_qemu.py --backend pd --log /tmp/pd-debug.log
python examples/bench_delivery/run_qemu.py --backend vm --log /tmp/vm-debug.log
```

For each backend, build `MICROKIT_BOARD=maaxboard MICROKIT_CONFIG=smp-benchmark`.
Run on machine queue, from the repository root:

```sh
mq run -s maaxboard1 -t 1 -d 180 \
    -c 'all sequences, payloads and resumptions verified' -e 'DELIVERY.FAIL:' \
    -f examples/bench_delivery/build/maaxboard/smp-benchmark/pd/loader.img \
    -l /tmp/maaxboard-pd-benchmark.log
```

Repeat with `vm` and `lr`. The dot in the error regex matches the literal separator;
unescaped `|` in a machine-queue completion pattern would mean alternation.

## Output and analysis

CSV-like records are prefixed to distinguish them from boot output:

* `META,backend,board,config,counter_hz,work_batch,repeats,read_pair_ticks`
* `C,repeat,case,mode,requested_hz,handler_steps,start,end,work_units,events,handled,resumed,callbacks,drain_ticks,stride`
* `S,repeat,case,sequence,publication_lateness,entry_delay,handler_duration,observed_resume_delay,relay_delay`

All sample deltas are ticks. `mode` is 0 baseline, 1 low-load, 2 open-loop.
Relay delay is publication-to-VMM receipt, valid as a causal stage for low-load
VM samples. A negative value means unavailable/not causal (PD, or an event
piggybacked on an already active guest handler). Callbacks cover the case and
its cleanup; drain includes the stop/done handshake. The sampled counter-read
pair is reported for transparency and is not subtracted.

The fixed-LR comparison, including the three-backend analysis script, lives in
`../../plot/2026-12-13-delivery-lr/`; use `BACKEND=lr` and
`run_qemu.py --backend lr` to reproduce its images and QEMU check.

Original raw logs, summaries, figures and the analysis script live in
`../../plot/2026-12-13-delivery/`. Validate debug logs with:

```sh
python plot/2026-12-13-delivery/analyze.py --validate-only /tmp/pd-debug.log /tmp/vm-debug.log
```

Analyse hardware performance logs with the same script, supplying `--output`
and optionally `--plots` (Matplotlib required). It rejects mixed debug/benchmark
or mixed-board comparisons. Conclusions apply to this synthetic event mechanism
and its instrumented integer workload; LibOS scheduling/application effects
require the next experiment.
