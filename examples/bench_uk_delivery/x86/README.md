<!-- Copyright 2026, UNSW; SPDX-License-Identifier: CC-BY-SA-4.0 -->
# Real Unikraft: x86 PD versus Linux KVM

Both backends boot this checkout's real Unikraft and run `../app/main.c`.
The application, allocator, RAMFS, ordinary work, event journal, top-half
computation and bottom-half allocation/check/free logic are shared. The
cooperative scheduler remains in use and main yields every16 work units.

The PD uses the Microkit dual-TCB feature, Carrels logical IRQ masking and
Notification delivery. Its passive event TCB preempts the lower-priority
Unikraft TCB within one address space. Both have the same hardware privilege
level. KVM uses native Unikraft x86 interrupt vectors and x2APIC, an in-kernel
irqchip, and `KVM_SIGNAL_MSI` targeting virtual APIC0/vector64. Its Linux
producer and vCPU threads are pinned to different physical cores.

The native KVM launcher loads the ELF64 segments and establishes the documented
32-bit multiboot entry state. It supplies memory/cmdline metadata, RTC reads,
and a measured TSC-frequency CPUID leaf. The vCPU's CPUID APIC ID is0 rather
than the physical host ID: Unikraft indexes its one-entry per-CPU area by that
ID during boot. KVM guest RAM is128MiB; the separate2MiB journal is at GPA
0x60000000. PD maps the same journal address and a64MiB heap.

Build in the existing Carrels Nix environment. The SDK userspace runtime and
local Microkit tool must match the dual-TCB implementation; building does not
update submodules or modify kernel/Monitor/FPU policy.

```sh
export MICROKIT_SDK="$PWD/dep/microkit/release/microkit-sdk-2.3.0-dev"
make -C examples/bench_uk_delivery/x86 BACKEND=pd all
make -C examples/bench_uk_delivery/x86 BACKEND=kvm all
python3 examples/bench_uk_delivery/x86/run_qemu.py --backend pd \
    --sdk "$MICROKIT_SDK" --log /tmp/uk-pd-qemu.log
```

QEMU cannot provide Intel VMX on an AMD/ARM development host. A separate
Unikraft VM build exercises native x86 interrupt delivery under TCG using
1536 self-IPIs, nested masking, live computation, allocator and RAMFS checks.
It reserves memory above128MiB because QEMU also backs the fixed journal GPA.
This special self-test is excluded from performance builds.

```sh
make -C examples/bench_uk_delivery/x86 BACKEND=kvm BENCH_SELFTEST=1 \
    BUILD_DIR="$PWD/examples/bench_uk_delivery/build/x86_64_generic/smp-debug/kvm-selftest" all
python3 examples/bench_uk_delivery/x86/run_qemu.py --backend kvm \
    --sdk "$MICROKIT_SDK" \
    --image examples/bench_uk_delivery/build/x86_64_generic/smp-debug/kvm-selftest/guest-32.elf \
    --log /tmp/uk-kvm-qemu.log
```

`guest-32.elf` uses Unikraft's multiboot wrapper; `guest.elf` is ELF64 with its
bootinfo section populated and is consumed by the native KVM launcher.
The default native build requires x2APIC, as provided by vb-105. The producer
startup protocol checks externally injected IRQ masking/replay, preemption
without a cooperative yield and idle wakeup. PD additionally checks eight IPC
message registers. Self-IPIs alone are not the native MSI validation.

Build performance and profiling variants separately:

```sh
make -C examples/bench_uk_delivery/x86 BACKEND=pd MICROKIT_CONFIG=smp-benchmark all
make -C examples/bench_uk_delivery/x86 BACKEND=kvm MICROKIT_CONFIG=smp-benchmark all
make -C examples/bench_uk_delivery/x86 BACKEND=pd MICROKIT_CONFIG=smp-benchmark \
    FREQUENCY_PROBE=1 \
    BUILD_DIR="$PWD/examples/bench_uk_delivery/build/x86_64_generic/smp-benchmark/pd-frequency" all
make -C examples/bench_uk_delivery/x86 BACKEND=kvm MICROKIT_CONFIG=smp-benchmark \
    FREQUENCY_PROBE=1 \
    BUILD_DIR="$PWD/examples/bench_uk_delivery/build/x86_64_generic/smp-benchmark/kvm-frequency" all
make -C examples/bench_uk_delivery/x86 BACKEND=pd RECEIVER_CPU=2 SOURCE_CPU=4 \
    BUILD_DIR="$PWD/examples/bench_uk_delivery/build/x86_64_generic/smp-debug/pd-vb105" all
```

Defaults are20ms/32 low-load events/one repeat for debug and100ms/512 events/
three repeats for benchmark. Receiver/source CPU indices default to2/4, physical
APIC IDs4/8 on vb-105; their SMT siblings are8/10. QEMU uses six emulated CPUs.
Use a separate BUILD_DIR when changing parameters within one configuration.
`run_pd.sh OUTPUT_DIR` uses machine queue for native debug and three
uninstrumented PD benchmark boots. Frequency probes are opt-in with
`FREQUENCY_PROBE=1`. Each queue run reboots vb-105;
save Linux ramfs results first. The padded rootserver module avoids the known
GRUB/kernel-segment overlap on this board.

On vb-105 Linux, run as root with `/dev/kvm`, perf and the msr module available.
Stage `guest.elf`, the normal launcher as `kvm-uk-bench`, the profiling launcher
as `kvm-uk-frequency`, and `run_linux.py` into a writable directory. Then run:

```sh
python3 run_linux.py /tmp/STAGED_DIRECTORY
```

This controller preserves and restores the original frequency policy, clamps
CPU2/4 and siblings8/10 to nominal4.4GHz, and records before/after real-frequency
probes around three formal process starts. Its `finally` block restores limits
on success, failure and handled interruption. Separate profiling binaries sample
physical core/reference cycles and APERF/MPERF over each workload's no-event
baseline. seL4 profiling owns/restores fixed counters1/2; Linux uses pinned perf
events including guest execution. Formal timing binaries contain no probes.

Both backends use `lfence;rdtsc;lfence` and shared-memory256-round clock-offset
calibration before and after the experiment. The guest's KVM TSC epoch can
differ from the host, so raw host/guest TSC subtraction is invalid. `XCLOCK`
records preserve offsets, minimum round trips and drift; drift beyond the
calibration brackets plus1us fails the run. seL4 converts BootInfo MHz to Hz;
Linux measures TSC against CLOCK_MONOTONIC_RAW. Timestamp cost is not subtracted.

All-event `Q` quantiles are enabled from the first performance build. Fixed
stride16 raw samples remain in the logs but do not determine high-rate tails.
The analyzer requires Matplotlib. It verifies every case and frequency window,
enforces a0.5% frequency
match, checks policy restoration and generates a plot beginning at0%:

```sh
python3 examples/bench_uk_delivery/x86/analyze.py plot/CAMPAIGN_DIRECTORY
```

This is a comparison of complete platform configurations at matched active
frequency. Heap size, address translation, platform clock, IRQ masking,
scheduler integration and kernel mitigation policy still differ. Normalized
throughput loss and absolute throughput are both reported. `KVMEXITS` counts
userspace exits, not all hardware VM exits. No-event baseline differences and
end-to-end tails must not be attributed solely to event injection.

The x86 libvmm backend uses the standard `x86_64_generic_vtx` SDK and the
unchanged KVM guest ELF. Build it with `BACKEND=libvmm`; its build directories
are under `build/x86_64_generic_vtx/CONFIG/libvmm`. `prepare_libvmm.py` loads
ELF segments and exports native entry/page-table/GDT symbols. The VMM supplies
multiboot metadata and starts at the native64-bit entry, with paging/write
protection and CR0 read shadow initialized consistently.

A limited benchmark-local x2APIC MSR adapter connects the unchanged guest's
APIC_BASE/SVR/EOI accesses to libvmm's software LAPIC. The source Notification
injects virtual IOAPIC0/pin0/vector64. EOI exits to the VMM; APICv is disabled.
This variant is distinct from KVM's in-kernel APICv configuration and does not
claim libvmm's APICv performance ceiling. Monitor/FPU policy remains the SDK
default. The producer uses the same compilation flags as the existing PD
producer. Existing guest TSC frequency uses the producer's BootInfo value.

`run_libvmm.sh OUTPUT_DIR` runs native vb-105 debug and three benchmark boots;
`SKIP_DEBUG=1` resumes after a separately completed native debug check. The
fast-boot Skylake debug image uses its own BUILD_DIR and CPU0/1 placement;
performance stays on vb-105 CPU2/4. TCG cannot execute the VT-x kernel, so the
VMM adapter is validated natively. No additional frequency probes are needed.

To include three completed libvmm boots alongside the old PD/KVM campaign:

```sh
python3 examples/bench_uk_delivery/x86/analyze.py plot/PD_KVM_CAMPAIGN \
    --libvmm-logs plot/LIBVMM_CAMPAIGN/libvmm-{1,2,3}.log \
    --output plot/LIBVMM_CAMPAIGN
```

The combined figure shows absolute throughput as bar height and relative
retention as percent labels. Old raw measurements are preserved. The report
records that libvmm uses a VT-x kernel build while the earlier PD data use
the non-VT-x SDK; these are complete platform configurations.

### Same-boot KVM APICv control

`run_apicv.py DIRECTORY` runs as root on vb-105. DIRECTORY must contain the
original measured `guest.elf` and `kvm-uk-bench`, plus a separate diagnostic
`kvm-uk-stats` launcher built with `-DKVM_STATS=1`. Formal runs always use the
original launcher. The controller alternates APICv on/off three times each,
then runs one diagnostic per mode. Diagnostic statistics are read after timing
and are excluded from performance figures. It refuses to unload a referenced
`kvm_intel`, records module parameters, verifies each mode and restores the
original APICv setting and CPU frequency limits in a finally block.

The existing receiver/source placement is CPU2/CPU4. CPU2/4 and SMT siblings8/10
are clamped to nominal4400000kHz for the comparison; no frequency probe runs.
`enable_apicv=N` retains the KVM in-kernel irqchip and does not move interrupt
handling into userspace. Kernel `KVM_GET_STATS_FD` counters distinguish all
vCPU exits from the launcher's existing userspace-only `KVMEXITS` count.

```sh
python3 examples/bench_uk_delivery/x86/analyze.py plot/PD_KVM_CAMPAIGN \
    --libvmm-logs plot/LIBVMM_CAMPAIGN/libvmm-{1,2,3}.log \
    --kvm-on-logs plot/APICV_CAMPAIGN/output/kvm-on-{1,2,3}.log \
    --kvm-off-logs plot/APICV_CAMPAIGN/output/kvm-off-{1,2,3}.log \
    --output plot/APICV_CAMPAIGN
```

The four-way comparison uses fresh paired KVM data, preserving earlier KVM
measurements without pooling them. The combined figure uses absolute heights,
percentage retention labels, and axes starting at zero.

### Unikraft as a Linux process with Signal delivery

The Unikraft submodule's `linuxu` branch contains a new x86_64 hosted PAL.
It builds a static Linux executable without host glibc. The receiver uses
Unikraft's buddy allocator, cooperative threads, TLS, VFS and RAMFS; the
application and event journal are shared with the existing comparison.
The sender is a separate Linux process; kill(SIGUSR1) enters a64KiB alternate
signal stack and rt_sigreturn resumes the interrupted Unikraft operation.
The231-byte linked upper-half function is byte-identical to the measured VM
function. The complete Linuxu executable differs because its platform is Linux.

```sh
make -C examples/bench_uk_delivery/x86 BACKEND=linuxu MICROKIT_CONFIG=smp-debug
examples/bench_uk_delivery/build/linuxu/smp-debug/linuxu-uk-bench \
    examples/bench_uk_delivery/build/linuxu/smp-debug/receiver.elf 2 4
make -C examples/bench_uk_delivery/x86 BACKEND=linuxu MICROKIT_CONFIG=smp-benchmark
```

No Microkit SDK or /dev/kvm is required. The receiver maps inherited fd3 as
its journal at0x60000000; the host launcher creates that memfd, calibrates TSC,
starts/pins the receiver and terminates its child when measurement completes.
Nested IRQ masks use rt_sigprocmask, idle wakeup uses rt_sigsuspend, and TLS
switching uses arch_prctl. These syscall costs are part of this platform's
baseline and must not be attributed entirely to asynchronous event delivery.
The callback only updates preallocated state; allocator and scheduler work
runs in ordinary Unikraft threads. Regular-signal coalescing is covered by the
journal drain, and all sequences/payloads/resumptions/bottom completions must pass.

`run_linuxu.py DIRECTORY` runs one native short validation and three formal
starts on vb-105. It expects receiver.elf/linuxu-uk-bench plus their debug
variants named receiver-debug.elf/linuxu-uk-bench-debug. As root, it matches
previous nominal4.4GHz policy limits on CPU2/4/8/10 and restores the originals.
No frequency probe is run. Add `--linuxu-logs .../linuxu-{1,2,3}.log` to the
existing analysis command to generate a five-backend figure in a new output
directory. Previous figures and raw data are retained unchanged.
