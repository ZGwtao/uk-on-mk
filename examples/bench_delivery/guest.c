/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "bench.h"

static uint64_t page_table[512] __attribute__((aligned(4096)));
extern char guest_vectors[];

static void mmu_init(void)
{
    /* Four 1-GiB identity blocks: low MMIO is Device, RAM is WB shareable. */
    page_table[0] = 1 | (1ULL << 2) | (1ULL << 10) | (1ULL << 53) | (1ULL << 54);
    for (unsigned i = 1; i < 4; i++) {
        page_table[i] = ((uint64_t)i << 30) | 1 | (3ULL << 8) | (1ULL << 10);
    }

    uint64_t mair = 0xff;
    uint64_t tcr = 32 | (1ULL << 8) | (1ULL << 10) | (3ULL << 12) | (1ULL << 23) | (2ULL << 32);
    uint64_t table = (uintptr_t)page_table;
    __asm__ volatile("dsb sy; msr mair_el1, %0; msr tcr_el1, %1; msr ttbr0_el1, %2; "
                     "isb; tlbi vmalle1; dsb sy; isb" ::"r"(mair),
                     "r"(tcr), "r"(table)
                     : "memory");
    uint64_t sctlr;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    sctlr |= 1 | (1ULL << 2) | (1ULL << 12);
    __asm__ volatile("msr sctlr_el1, %0; isb" ::"r"(sctlr) : "memory");
}

static void gic_init(void)
{
#if defined(BOARD_maaxboard)
    volatile uint32_t *dist = (volatile uint32_t *)0x38800000;
    dist[0] = 0x13;
    dist[0x104 / 4] = 1U << (BENCH_IRQ - 32);
    uint64_t priority = 0xff;
    uint64_t enable = 1;
    __asm__ volatile("msr icc_pmr_el1, %0; msr icc_igrpen1_el1, %1; isb" ::"r"(priority), "r"(enable) : "memory");
#else
    volatile uint32_t *dist = (volatile uint32_t *)0x08000000;
    volatile uint32_t *cpu = (volatile uint32_t *)0x08010000;
    dist[0] = 1;
    dist[0x104 / 4] = 1U << (BENCH_IRQ - 32);
    cpu[4 / 4] = 0xff;
    cpu[0] = 1;
#endif
    __asm__ volatile("dsb sy; isb" ::: "memory");
}

void guest_irq(void)
{
    uint64_t irq;
#if defined(BOARD_maaxboard)
    __asm__ volatile("mrs %0, icc_iar1_el1" : "=r"(irq));
#else
    volatile uint32_t *cpu = (volatile uint32_t *)0x08010000;
    irq = cpu[0x0c / 4];
#endif
    if ((irq & 0x3ff) == BENCH_IRQ) {
        bench_handler((bench_shared *)SHARED_ADDRESS);
    } else {
        atomic_store(&((bench_shared *)SHARED_ADDRESS)->error, 1000 + irq);
    }

#if defined(BOARD_maaxboard)
    __asm__ volatile("msr icc_eoir1_el1, %0; isb" ::"r"(irq) : "memory");
#else
    cpu[0x10 / 4] = irq;
#endif
}

void guest_bad_exception(void)
{
    uint64_t syndrome;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(syndrome));
    atomic_store(&((bench_shared *)SHARED_ADDRESS)->error, 0x100000000ULL | syndrome);
    for (;;) {
        __asm__ volatile("wfe");
    }
}

void guest_main(void)
{
    __asm__ volatile("msr vbar_el1, %0; isb" ::"r"(guest_vectors) : "memory");
    mmu_init();
    gic_init();
    __asm__ volatile("msr daifclr, #2" ::: "memory");
    bench_ordinary((bench_shared *)SHARED_ADDRESS);
}
