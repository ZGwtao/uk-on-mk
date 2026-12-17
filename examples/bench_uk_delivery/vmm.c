/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <microkit.h>
#include <string.h>
#include <libvmm/libvmm.h>
#include <libvmm/tcb.h>
#include <libvmm/arch/aarch64/fault.h>
#include <sddf/util/cache.h>
#include "bench.h"
#include "guest_entry.h"

extern char _binary_guest_bin_start[];
extern char _binary_guest_bin_end[];
extern char _binary_vm_dtb_start[];
extern char _binary_vm_dtb_end[];
static bench_shared *shared = (bench_shared *)SHARED_ADDRESS;
static uint64_t relay_command;
static uint64_t relayed;
static bool reconsider_pending;
#if MINIMAL_LR
static bool lr_busy;
#define BENCH_LR_INDEX 0
#if defined(CONFIG_ARM_GIC_V3_SUPPORT)
#define BENCH_LR_GROUP 1
#else
#define BENCH_LR_GROUP 0
#endif
#endif

static void fail(unsigned reason)
{
    atomic_store(&shared->error, reason);
}

static void acknowledge(irq_routing_info_t route, void *cookie)
{
    reconsider_pending = true;
}

static void inject_pending(void)
{
#if MINIMAL_LR
    /* Single fixed doorbell: the guest never disables SPI 40 after boot.
     * handled counts journal records, not EOI completion, and must not be used
     * to decide whether this LR can be overwritten. */
    if (!lr_busy) {
        microkit_vcpu_arm_inject_irq(0, BENCH_IRQ, 0, BENCH_LR_GROUP, BENCH_LR_INDEX);
        lr_busy = true;
    }
#else
    bool success = virq_inject(ARM_GIC_IRQ_ROUTE(0, BENCH_IRQ));
    if (!success) {
        fail(10);
    }
#endif
}

void init(void)
{
    arch_guest_init_t args = { 0 };
    args.num_vcpus = 1;
    args.num_guest_ram_regions = 1;
    args.guest_ram_regions[0] = (struct guest_ram_region) {
        .vmm_vaddr = (void *)GUEST_ADDRESS,
        .gpa_start = GUEST_ADDRESS,
        .size = GUEST_RAM_SIZE,
    };
    bool success = guest_init(args);
    if (!success) {
        fail(11);
        return;
    }

    success = virq_register(ARM_GIC_IRQ_ROUTE(0, BENCH_IRQ), acknowledge, NULL);
    if (!success) {
        fail(12);
        return;
    }

    size_t size = _binary_guest_bin_end - _binary_guest_bin_start;
    memcpy((void *)(GUEST_ADDRESS + 0x100000), _binary_guest_bin_start, size);
    memcpy((void *)GUEST_ADDRESS, _binary_vm_dtb_start, _binary_vm_dtb_end - _binary_vm_dtb_start);
    cache_clean_and_invalidate(GUEST_ADDRESS, GUEST_ADDRESS + GUEST_RAM_SIZE);
    microkit_vcpu_arm_write_reg(0, seL4_VCPUReg_CNTVOFF, 0);
    success = guest_start(UK_GUEST_ENTRY, GUEST_ADDRESS, 0);
    if (!success) {
        fail(13);
    }
}

void notified(microkit_channel ch)
{
    if (ch != 0) {
        fail(14);
        return;
    }

    if (!atomic_load(&shared->booted) && atomic_load(&shared->mask_test) == 0) {
        tcb_print_regs(0);
        return;
    }

    uint64_t now = bench_now();
    uint64_t current = atomic_load_explicit(&shared->command, memory_order_acquire);
    if (current != relay_command) {
        relay_command = current;
        relayed = 0;
    }

    uint64_t available = atomic_load_explicit(&shared->published, memory_order_acquire);
    while (relayed < available) {
        atomic_store_explicit(&shared->events[relayed++].relay, now, memory_order_release);
    }

    if (atomic_load(&shared->handled) < available) {
        inject_pending();
    }
}

seL4_Bool fault(microkit_child child, microkit_msginfo msginfo, microkit_msginfo *reply)
{
#if MINIMAL_LR
    if (microkit_msginfo_get_label(msginfo) == seL4_Fault_VGICMaintenance) {
        seL4_Word index = microkit_mr_get(seL4_VGICMaintenance_IDX);
        if (child != 0 || index != BENCH_LR_INDEX) {
            fail(40);
            return seL4_False;
        }

        if (!lr_busy) {
            fail(41);
            return seL4_False;
        }

        /* The kernel has consumed the EOI maintenance indication. LR0 can now
         * be reused; generic libvmm LR shadows were deliberately not populated. */
        lr_busy = false;
        if (atomic_load(&shared->published) > atomic_load(&shared->handled)) {
            inject_pending();
        }

        *reply = microkit_msginfo_new(0, 0);
        return seL4_True;
    }
#endif
    bool success = fault_handle(child, msginfo);
    if (!success) {
        fail(15);
        return seL4_False;
    }

    /* libvmm coalesces repeated injections while an LR is pending. Recheck the
     * journal after maintenance clears that LR, so an arrival after the guest
     * sampled its producer index cannot strand the final completion. */
    if (reconsider_pending) {
        reconsider_pending = false;
        if (atomic_load(&shared->published) > atomic_load(&shared->handled)) {
            inject_pending();
        }
    }

    *reply = microkit_msginfo_new(0, 0);
    return seL4_True;
}
