<!-- Copyright 2026, UNSW
     SPDX-License-Identifier: CC-BY-SA-4.0 -->
# seL4 x86 preemptive PD delivery

This original bare-PD/Linux comparison now lives under `examples/bench_pd_delivery`.
Its shared workload remains in the repository-root `linux-bench-common` so the
Linux Signal, Linux KVM and seL4 variants continue using the same workload code.
Boot-module padding is shared through `scripts/pad_boot_module.py`. Build and
measurement behavior are unchanged by the directory move.

This adds an x86 PD counterpart to the Linux Signal/KVM experiment. It uses
the local modified Microkit dual-TCB prototype: receiver priority100 passive
event TCB, priority80 background TCB, same address space, separate stacks/SCs.
The high TCB's SC is bound to its Notification using the existing Monitor
mechanism. Both receiver SCs use full1000/1000us budget/period. The event TCB
blocks in the dispatcher until notified; its common handler then preempts
the background computation and returns to the dispatcher.

The source is a separate PD at priority80 on a different core. A notification
is a coalescing doorbell; the sequence journal preserves all events. There is
no additional physical device IRQ, software interrupt vector or explicit
Suspend/Resume in this experiment. Interrupt storms and explicit background
IRQ masking are outside this unmasked delivery experiment.

## Build and validate

The benchmark uses `../../linux-bench-common/work.c` and `bench.h`. The shared MR
is relocated to0x60000000 to avoid Microkit's executable at0x200000; this does
not affect the common work machine code, which takes a pointer argument.
The portable Linux binaries were built with Debian /usr/bin/gcc, so this
benchmark deliberately uses the same compiler and general-register-only,
no-red-zone, freestanding O3 flags. Nix supplies Microkit's toolchain and tools.
The common work .text has been verified byte-identical in all three backends.
No FPU or Monitor scheduling policy is changed.

```sh
nix develop /path/to/carrels
export MICROKIT_SDK="$PWD/dep/microkit/release/microkit-sdk-2.3.0-dev"
make -C examples/bench_pd_delivery MICROKIT_CONFIG=smp-debug
python examples/bench_pd_delivery/run_qemu.py --sdk "$MICROKIT_SDK" \
  --receiver-cpu 2 --source-cpu 4 --log /tmp/pd-x86-debug.log
make -C examples/bench_pd_delivery MICROKIT_CONFIG=smp-benchmark
```

The workspace SDK's x86 smp-debug/smp-benchmark libmicrokit and Monitor were
rebuilt from the modified checkout. The benchmark kernel was also rebuilt
from local Carrels seL4 during native boot diagnosis and was byte-identical
to the prior SDK kernel. Existing initialisers were retained. To reproduce that rebuild:

```sh
cd dep/microkit
python build_sdk.py --sel4=/path/to/carrels/dep/sel4 --boards=x86_64_generic \
  --configs=smp-debug,smp-benchmark --skip-sel4 --skip-initialiser \
  --skip-tool --skip-docs --skip-tar
```

The local `dep/microkit/target/debug/microkit` tool must match the prototype.
Default receiver/source CPU indices are2/4; pass RECEIVER_CPU/SOURCE_CPU to
make and the corresponding QEMU arguments to change them. Build directories
separate configuration and CPU placement. Duration/samples/repeats have flag
stamps; defaults are20ms/32/1 debug and100ms/512/3 benchmark.

Machine queue uses the identifier `vb_105`, whose display name is vb-105:

```sh
mq run -s vb_105 -t 1 -d 180 \
  -c 'all sequences, payloads and resumptions verified' -e 'DELIVERY.FAIL:' \
  -f "$MICROKIT_SDK/board/x86_64_generic/smp-benchmark/elf/sel4.elf" \
  -f examples/bench_pd_delivery/build/smp-benchmark/cpu2-4/loader-padded.img \
  -l /tmp/vb105-pd-benchmark.log
```

Run QEMU first, native smp-debug next and native smp-benchmark for performance.
Machine queue reboots the board; preserve Linux ramfs results before starting.
All runs must end with the exact DELIVERY|PASS line. The host parser is:

```sh
python linux-bench-common/analyze.py /tmp/vb105-pd-benchmark.log --output /tmp/pd-analysis
```

## Measurement contract

Timing and workload follow linux-bench-common/README.md: 64-step ordinary
batches, zero/64-step handlers, one-outstanding low-load latency, open-loop
1k/10k/50k events/s, source-side window/progress snapshots, identical common
handler entry and observed-return points. Full checksums and all sequence,
payload, completion and resumption counts are verified outside timing.
Printing is outside measured cases through polled COM1 I/O-port syscalls,
including smp-benchmark where kernel DebugPutChar is disabled. The source
explicitly initialises COM1 to115200/8N1 before logging, independently of
firmware or GRUB UART state.

The same `lfence; rdtsc; lfence` instruction sequence is used in both contexts.
The kernel's prefilled x86 TSC-frequency BootInfo supplies MHz, converted to
Hz; it is distinct from Linux's CLOCK_MONOTONIC_RAW calibration and may have
MHz quantisation. Two 256-round shared-memory calibrations50ms apart estimate
cross-core offset and its half-interval uncertainty; a third checks final
drift. Signed corrected entry delays retain uncertainty instead of clamping
negative samples. CPUS records both seL4 CPU indices and CPUID APIC IDs so
physical placement can be checked against saved Linux /proc/cpuinfo.

QEMU validates correctness only. Native smp-debug results are excluded from
performance comparisons. Three seL4 repeats share one boot; the three Linux
samples are separate processes within another boot. Kernel scheduling,
power/frequency management, security mitigations, FPU context policy and
serial activity differ, even on the same hardware. The comparison measures
these configurations, not an isolated kernel transition cost or a full LibOS.
Raw logs, hashes, analysis scripts and figures live under
`../../plot/2026-12-13-sel4-x86-delivery/`.

## vb-105 boot-module placement

The native benchmark initially reset before userspace. A printing-enabled
non-debug diagnostic kernel showed kernel physical range0x100000–0xa38000,
but initial-user-image expansion at0x7e3000–0x8b8000. This overwrote live kernel
code. GRUB can place a small module in a gap between the kernel ELF's PT_LOAD
segments; seL4 x86 boot code assumes the module end exceeds the whole kernel
range (an assertion in debug builds). The debug module happened to be placed
higher, and QEMU places its initrd higher too.

`loader-padded.img` adds trailing zeros to a minimum16MiB, too large to fit
that gap. The ELF loadable segments and benchmark instructions are unchanged.
Use this module and the native ELF64 kernel for machine queue; QEMU still
needs the ELF32 kernel container. `scripts/pad_boot_module.py` never truncates an
input larger than the minimum. The workaround changes boot packaging only;
no external seL4 source or kernel performance configuration was modified.
The diagnostic kernel/log is separate and excluded from performance data.
