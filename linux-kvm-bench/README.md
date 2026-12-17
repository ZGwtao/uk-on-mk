<!-- Copyright 2026, UNSW
     SPDX-License-Identifier: CC-BY-SA-4.0 -->
# Linux KVM interrupt delivery benchmark

Build: `make -C linux-kvm-bench` from the repository root.
Run: `./linux-kvm-bench/kvm-bench RECEIVER_CPU SOURCE_CPU [DURATION_MS] [SAMPLES] [REPEATS]`.
Requires read/write access to `/dev/kvm` and KVM_CAP_SIGNAL_MSI.

The source injects MSI to an in-kernel irqchip while a computing vCPU stays in
KVM_RUN. The bare-metal guest's architectural IRQ handler executes the same
common C as the Signal benchmark, EOIs and returns with iretq. KVM host and
vCPU threads share one address space as required by the KVM API.

Run `make -C linux-kvm-bench check-guest` for the limited TCG guest IRQ check.
Full documentation, paired-run script and measurement boundaries are in
[../linux-bench-common/README.md](../linux-bench-common/README.md).
KVM API reference: https://docs.kernel.org/virt/kvm/api.html
