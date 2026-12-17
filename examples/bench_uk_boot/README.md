# x86 Unikraft boot: Linux process, KVM and seL4 PD

A separate boot-only example, using the Linuxu platform on the Unikraft linuxu
branch. No application or event-delivery workload is timed. All targets share
buddy allocation, cooperative main-thread scheduling, VFS/RAMFS, CPU RNG and
8MiB allocation conventions. Main captures the endpoint before validation or
reporting. The application then validates allocator and RAMFS operation.

The timed interval is platform C entry to application main, captured with two
ordered TSC reads in the same receiver on CPU2. It excludes process/VM/PD object
creation and ELF loading. KVM's early assembly precedes its C-entry timestamp.
The previous AArch64 VM comparison instead started before vCPU activation and
ended on a VMM notification. Its PD measured platform entry to application
entry. The new common in-image interval removes report overhead and explicitly
standardizes the three x86 targets; it is not total provisioning latency.

`CONFIG_UKPLAT_BOOT_TIME` is default-off; it records at linuxu_start,
carrels_boot and KVM _ukplat_entry. Existing images without this option retain
their behavior. Carrels now honors an explicitly selected CPU RNG instead of
also registering its fallback driver. Existing Carrels defaults are preserved.

Build from the repository's Nix shell:

```sh
for backend in linuxu kvm pd; do
 make -C examples/bench_uk_boot/x86 BACKEND="$backend" MICROKIT_CONFIG=smp-debug
 make -C examples/bench_uk_boot/x86 BACKEND="$backend" MICROKIT_CONFIG=smp-benchmark
done
```

Native Linux usage:
`boot-linuxu receiver.elf 2 100` / `boot-kvm receiver.elf 2 100`.
KVM reuses the validated source-level ELF/multiboot adapter from the delivery
example, but has its own images, app/configs/build tree and metadata. The host
RAM_SIZE override defaults to the old value for all existing launchers.
No other example's generated metadata is used.

PD metadata creates100 distinct PDs (5 for debug), each with separate8MiB heap
and report page. All run on CPU2 in descending priorities and block when done;
a controller on CPU4 waits for every record before emitting UART output. Each
PD has a full100ms SC. Monitor scheduling and FPU defaults remain intact.
Memory and kernel initialization are outside the measured interval. Multiple
fresh images are used rather than resetting possibly dirty live Unikraft state.

QEMU correctness scripts support PD and VM. For the VM QEMU image, use a
separate BUILD_DIR with BOOT_QEMU=1 to emit a debug-port completion marker;
measured KVM images omit that marker. QEMU timings never enter the plot.

`x86/run_linux.py DIRECTORY` performs native5-boot correctness runs followed
by100 formal boots for each Linux backend, with reversible nominal4.4GHz
limits on CPU2/4/8/10. It requires prepared executables and ELF variants named
linuxu[-debug].elf and kvm[-debug].elf. Mark Linuxu ELF files executable.
No frequency probes run. `x86/run_pd.sh OUTPUT` performs machine-queue debug
and benchmark runs on vb-105; it reboots the machine, so retrieve Linux logs
before invoking it. `x86/analyze.py CAMPAIGN` validates and plots all300 formal
boots; raw logs and figures live under dated plot campaigns. No commits made.

Linuxu boot diagnostics use separate build directories with `BOOT_PROFILE=1`
for phase/resource/syscall counters, `BOOT_NOHUGEPAGE=1` for per-heap
`MADV_NOHUGEPAGE`, or `BOOT_PREFAULT=1` to move image/heap preparation before
the timestamp. All three default to zero. Prefault preparation time is
reported separately; this mode does not measure total startup cost.
`x86/run_breakdown.py DIRECTORY --count 100 --batches 3` runs interleaved
original/control/prefault/profile/profile-prefault/nohuge/profile-nohuge images.
It requires executable `<variant>.elf` files and `boot-linuxu`, and preserves
raw records plus frequency-policy restoration checks. The methodology,
mapping snapshots and findings are in `plot/2026-12-17-linuxu-boot-breakdown/`.

KVM diagnostics use `KVM_BOOT_PROFILE=1` in a separate `BUILD_DIR`. Markers
record guest TSC values in memory and report them after the timed interval;
they do not issue per-marker hypercalls. `boot-kvm-analysis` adds host resource
counters, KVM binary statistics and `normal|nohuge|prefault` RAM controls.
Host RAM preparation precedes ELF loading and does not prepopulate EPT.
`run_kvm_breakdown.py` runs original and diagnostic controls with reversible
frequency settings. `trace_kvm_boot.py` uses a temporary PID-filtered tracefs
instance, including the guest TSC offset, for separate diagnostic exit traces.
See `plot/2026-12-17-kvm-boot-breakdown/` for raw data and methodology.
