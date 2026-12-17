/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <microkit.h>
#include <sel4/arch/vmenter.h>
#include <string.h>
#include <libvmm/libvmm.h>
#include <libvmm/arch/x86_64/apic.h>
#include <libvmm/arch/x86_64/cpuid.h>
#include <libvmm/arch/x86_64/fault.h>
#include <libvmm/arch/x86_64/guest_time.h>
#include <libvmm/arch/x86_64/vcpu.h>
#include <libvmm/arch/x86_64/vmcs.h>
#include "bench.h"
#include "guest_boot.h"

#define RAM_HVA 0x80000000UL
#define RAM_SIZE 0x8000000UL
#define DOORBELL_PIN 0
extern char _binary_guest_bin_start[], _binary_guest_bin_end[];
extern struct ioapic_regs ioapic_regs;
extern guest_t guest;
static bench_shared *shared = (void *)SHARED_ADDRESS;
static uint64_t previous_command, relayed;
static uint64_t apic_base = 0xfee00900;

static void fail(unsigned code)
{
    atomic_store(&shared->error, code);
    microkit_dbg_puts("UKVMM|FAIL\n");
}

static void write_guest_word(uintptr_t address, uint64_t value)
{
    *(uint64_t *)(RAM_HVA + address) = value;
}

static void multiboot_info(void)
{
    uint32_t *info = (void *)(RAM_HVA + 0x8000);
    info[0] = (1U << 0) | (1U << 2) | (1U << 6) | (1U << 9);
    info[1] = 640;
    info[2] = RAM_SIZE / 1024 - 1024;
    info[4] = 0x9100;
    strcpy((char *)(RAM_HVA + 0x9100), "ukdelivery");
    info[11] = 24;
    info[12] = 0x9000;
    struct __attribute__((packed)) {
        uint32_t size;
        uint64_t address, length;
        uint32_t type;
    } memory = { 20, 0x100000, RAM_SIZE - 0x100000, 1 };
    memcpy((void *)(RAM_HVA + 0x9000), &memory, sizeof(memory));
    info[16] = 0x9200;
    strcpy((char *)(RAM_HVA + 0x9200), "ukdelivery-libvmm");
    write_guest_word(GUEST_UK_PLAT_NATIVE_SARG, 0x8000);
    write_guest_word(GUEST_UK_PLAT_NATIVE_SSTACKP, GUEST_MULTIBOOT_BOOTSTACK);
    write_guest_word(GUEST_UK_PLAT_NATIVE_SENTRY, GUEST_MULTIBOOT_ENTRY);
}

void init(void)
{
    arch_guest_init_t args = { 0 };
    args.bsp = true;
    args.num_guest_ram_regions = 2;
    args.guest_ram_regions[0] = (struct guest_ram_region) {
        .vmm_vaddr = (void *)RAM_HVA,
        .gpa_start = 0,
        .size = RAM_SIZE,
    };
    args.guest_ram_regions[1] = (struct guest_ram_region) {
        .vmm_vaddr = (void *)SHARED_ADDRESS,
        .gpa_start = SHARED_ADDRESS,
        .size = 0x200000,
    };
    if (!guest_init(args)) {
        fail(201);
        return;
    }

    uint64_t frequency;
    do {
        frequency = atomic_load_explicit(&shared->clock_hz, memory_order_acquire);
    } while (!frequency);
    guest.tsc_hz = frequency;
    bool registered = virq_register(X86_IOAPIC_IRQ_ROUTE(0, DOORBELL_PIN), NULL, NULL);
    if (!registered) {
        fail(206);
        return;
    }
    memcpy((void *)(RAM_HVA + 0x100000), _binary_guest_bin_start, _binary_guest_bin_end - _binary_guest_bin_start);
    multiboot_info();
    ioapic_regs.ioredtbl[DOORBELL_PIN] = BENCH_VECTOR;
    seL4_VCPUContext context = { 0 };
    bool success = guest_start_long_mode(GUEST_LCPU_START64, GUEST_X86_BPT_PML4, GUEST_GDT64,
                                         GUEST_GDT64_END - GUEST_GDT64 - 1, &context);
    if (!success) {
        fail(202);
        return;
    }
    uint64_t cr0 = microkit_vcpu_x86_read_vmcs(0, VMX_GUEST_CR0);
    cr0 |= 1U << 16;
    microkit_vcpu_x86_write_vmcs(0, VMX_GUEST_CR0, cr0);
    /* CR0.PG is masked by libvmm. Its read shadow must also expose paging. */
    microkit_vcpu_x86_write_vmcs(0, VMX_CONTROL_CR0_READ_SHADOW, cr0);
    microkit_dbg_puts("UKVMM|started unmodified Unikraft ELF; software LAPIC; x2APIC MSR compatibility\n");
}

void notified(microkit_channel channel)
{
    if (channel != 0) {
        fail(203);
        return;
    }
    if (!atomic_load(&shared->mask_test)) {
        vcpu_print_regs(0);
        return;
    }
    uint64_t command = atomic_load(&shared->command);
    if (command != previous_command) {
        previous_command = command;
        relayed = 0;
    }
    uint64_t available = atomic_load_explicit(&shared->published, memory_order_acquire);
    uint64_t now = bench_now();
    while (relayed < available) {
        atomic_store_explicit(&shared->events[relayed++].relay, now, memory_order_release);
    }
    if (!virq_inject(X86_IOAPIC_IRQ_ROUTE(0, DOORBELL_PIN))) {
        fail(204);
    }
}

/* Preserve the guest ELF used in KVM. Only its boot-time CPUID and x2APIC
 * register interface need adaptation to libvmm's existing software LAPIC. */
static bool compatibility_exit(seL4_Word reason)
{
    seL4_VCPUContext *context = vcpu_exit_get_context();
    if (reason == 10) {
        uint32_t leaf = context->eax;
        if (leaf == 1) {
            if (!emulate_cpuid(context)) {
                return false;
            }
            context->ecx |= 1U << 21;
            return true;
        }
        if (leaf == 0x40000000 || leaf == 0x40000010) {
            context->eax = leaf == 0x40000000 ? 0x40000010 : guest_time_tsc_hz() / 1000;
            context->ebx = context->ecx = context->edx = 0;
            return true;
        }
    }
    if (reason == 31 || reason == 32) {
        uint32_t msr = context->ecx;
        if (msr == 0x1b) {
            if (reason == 31) {
                context->eax = apic_base;
                context->edx = 0;
            } else {
                uint64_t value = ((uint64_t)(uint32_t)context->edx << 32) | (uint32_t)context->eax;
                if ((value & ~0xfffULL) != 0xfee00000 || !(value & (1U << 11))) {
                    return false;
                }
                apic_base = value;
            }
            return true;
        }
        if (msr >= 0x800 && msr <= 0x8ff) {
            unsigned offset = (msr - 0x800) << 4;
            if (reason == 31) {
                uint32_t value;
                if (!lapic_read_fault_handle(offset, &value)) {
                    return false;
                }
                context->eax = value;
                context->edx = 0;
                return true;
            }
            return lapic_write_fault_handle(offset, context->eax);
        }
    }
    return false;
}

static bool is_compatibility_exit(seL4_Word reason)
{
    uint32_t ecx = microkit_mr_get(SEL4_VMENTER_FAULT_ECX);
    if (reason == 10) {
        uint32_t leaf = microkit_mr_get(SEL4_VMENTER_FAULT_EAX);
        return leaf == 1 || (leaf == 0x40000000 || leaf == 0x40000010);
    }
    if (reason == 31 || reason == 32) {
        return ecx == 0x1b || (ecx >= 0x800 && ecx <= 0x8ff);
    }
    return false;
}

seL4_Bool fault(microkit_child child, microkit_msginfo msginfo, microkit_msginfo *reply)
{
    seL4_Word reason = microkit_mr_get(SEL4_VMENTER_FAULT_REASON_MR);
    bool success;
    if (is_compatibility_exit(reason)) {
        vcpu_cache_exit_state(msginfo);
        success = compatibility_exit(reason);
        if (success) {
            guest_time_maintenance();
            vcpu_exit_prepare_resume(vcpu_exit_get_instruction_len());
        }
    } else {
        success = fault_handle(child, msginfo);
    }
    if (!success) {
        vcpu_print_regs(child);
        fail(205);
        return seL4_False;
    }
    *reply = microkit_msginfo_new(0, 0);
    return seL4_True;
}
