<!-- Copyright 2026, UNSW
     SPDX-License-Identifier: CC-BY-SA-4.0 -->

# Preemptive event delivery: PD versus libvmm VM

Status: implemented; both QEMU debug backends, native GICv3 debug, and MaaXBoard
benchmark backends passed. Raw results are in `../../plot/2026-12-13-delivery/`.
No commits were made.

This is the mechanism experiment, not a LibOS application-performance result.
Linux signals and x86 are deferred. Both backends use the Carrels Microkit SDK,
the same AArch64 integer workload and handler C source, and a synthetic source
on CPU 1. Receiver/guest executes on CPU 0. Source publishes sequence-numbered
records in shared memory before signalling. Notification is a coalescing doorbell;
records, rather than notification counts, preserve events.

* PD: priority-100 passive event TCB and priority-80 ordinary TCB share one PD.
* VM: priority-100 VMM uses libvmm to inject SPI 40 into a priority-80 single-vCPU
  bare-metal guest. Guest takes an architectural IRQ and returns with eret.
* Both paths use full SCs and the same kernel/configuration per board. Guest
  stage-1 MMU and caches are enabled, with normal write-back inner-shareable RAM
  and device GIC mappings, avoiding an unfair MMU-off uncached guest baseline.
* No drivers, network stack, guest Linux, applications, observer PD or timer IRQ
  are included. The source clock is the physical generic counter (CNTPCT), also
  read directly by PD/guest. QEMU is correctness-only. Performance uses MaaXBoard
  smp-benchmark. GICv2 on QEMU and GICv3 on MaaXBoard are distinct configurations.

Two measurement families:

1. Low-load entry/return observations, one outstanding event with a quiet gap.
   Record publication-to-event-service-start, common handler duration and the first
   ordinary-loop observation after handler completion. The last metric includes
   the remaining ordinary-loop batch and instrumentation, not just eret/context
   switch time. Sender syscall return is not used as a delivery acknowledgement.
2. Open-loop fixed-rate arrivals, alongside the identical ordinary computation.
   Compare completed work per elapsed counter tick against the no-event baseline
   for the same backend. Sweep offered rates and common handler work. Report
   actual source lateness, event counts, batching and drain time. Never silently
   count dropped/coalesced notifications as completed events or assume the source
   met its requested rate. Raw per-event deltas are dumped after timed work.

The ordinary loop performs 64 xorshift steps per work unit and checks for resumed
handlers between units. A checksum keeps the computation live. The shared progress
counter adds equal instrumentation to both backends. The source samples progress
at timed-window boundaries independently, so an interrupt-starved receiver does
not extend its own measurement interval before reporting. Repetitions reset state;
raw records identify backend, board, configuration, repeat, case and frequency.

Source-to-entry includes publishing and source-kernel/receiver delivery overhead.
The timestamp is taken before per-event computation, after common journal
selection/bookkeeping, rather than at the first exception-vector instruction.
VM additionally records Notification receipt in the VMM, separating the common
source-to-VMM portion from virtual IRQ injection/guest entry. The hardware guest
exception prologue and PD runtime dispatcher are intentionally included in their
respective delivery paths. Default builds use general registers only, identical
optimisation flags and prefaulted/static memory. No printing occurs in the timed
handler or ordinary path; MaaXBoard benchmark output uses the source PD's UART
mapping outside measured windows because benchmark kernels disable DebugPutChar.

Analysis reports tick frequency, distributions and sample counts, absolute
no-event throughput, per-backend normalised slowdown, actual arrival rates and
backlog/drain behaviour. Repetitions within a boot are labelled as such; they
are not independent machine reboots. No causal claim about complete LibOS
schedulers is made from this synthetic experiment. Raw logs, hashes, analysis
scripts and exported figures belong under plot/.

## Fixed-LR control

The `lr` backend is a specialised control for the software part of the existing
VM injection path. Its guest binary, common handler, source journal and kernel
injection API are unchanged. Instead of `virq_inject` and generic VGIC
maintenance handling, the VMM owns LR0 with a busy flag, injects SPI 40 into
vCPU 0, and releases ownership only on the corresponding maintenance fault.
It checks for newly published records before replying and can reuse LR0 then.
An arrival while busy remains in the journal. This avoids treating handler
completion as proof that the guest has already executed EOI.

This mode deliberately does not implement generic IRQ enable/routing/priority
changes, multiple interrupt arbitration or overflow queues. The guest permanently
enables its one SPI before starting the benchmark. Guest boot and other faults
still use libvmm. Both paths use seL4's LR injection, whose EOI maintenance
behaviour remains enabled; neither bypasses the VMM as GICv4 direct injection
would. Thus the comparison isolates a specialised VMM software path, rather
than two distinct hardware delivery mechanisms.
