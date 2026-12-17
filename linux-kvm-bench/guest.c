/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "bench.h"

struct idt_gate {
    uint16_t low, selector;
    uint8_t ist, attributes;
    uint16_t middle;
    uint32_t high, reserved;
} __attribute__((packed));

static const uint64_t gdt[] = { 0, 0x00af9b000000ffff, 0x00cf93000000ffff };
static struct idt_gate idt[256] __attribute__((aligned(16)));
static bench_shared *const shared = (bench_shared *)SHARED_ADDRESS;
extern void irq_entry(void);
extern void fatal_entry(void);

void guest_irq(void)
{
    bench_handler(shared);
    *(volatile uint32_t *)0xfee000b0 = 0;
}

void guest_fatal(void)
{
    atomic_store(&shared->error, 100);
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}

#ifdef QEMU_SELFTEST
static void putc_debug(char value)
{
    __asm__ volatile("outb %0, $0xe9" ::"a"(value));
}

static void selftest(void)
{
    for (unsigned work = 0; work <= 64; work += 64) {
        shared->handler_work = work;
        for (uint64_t sequence = 1; sequence <= 256; sequence++) {
            __asm__ volatile("cli" ::: "memory");
            event_record *event = &shared->events[sequence - 1];
            event->payload = bench_payload(sequence);
            event->published = bench_now();
            atomic_store_explicit(&shared->published, sequence, memory_order_release);
            *(volatile uint32_t *)0xfee00300 = 0x40000 | BENCH_IRQ;
            /* Keep a live xorshift computation across interrupt delivery and
             * verify it independently after the handler returns. */
            uint64_t value = sequence;
            volatile uint64_t steps = 0;
            __asm__ volatile("sti" : "+r"(value)::"memory");
            do {
                value = bench_mix(value);
                steps++;
                __asm__ volatile("" : "+r"(value));
            } while (atomic_load_explicit(&shared->handled, memory_order_acquire) != sequence);

            uint64_t expected_computation = sequence;
            for (uint64_t i = 0; i < steps; i++) {
                expected_computation = bench_mix(expected_computation);
            }

            if (value != expected_computation) {
                guest_fatal();
            }

            uint64_t expected = bench_payload(sequence);
            for (unsigned i = 0; i < work; i++) {
                expected = bench_mix(expected);
            }

            if (event->result != expected || event->entered < event->published) {
                guest_fatal();
            }
        }

        atomic_store(&shared->published, 0);
        atomic_store(&shared->handled, 0);
    }

    const char *message = "KVM-GUEST|PASS: 512 architectural self-IPI deliveries\n";
    while (*message) {
        putc_debug(*message++);
    }

    __asm__ volatile("outl %0, %w1" ::"a"(0x10), "d"(0xf4));
    for (;;) {
        __asm__ volatile("hlt");
    }
}
#endif

void guest_main(void)
{
    for (unsigned vector = 0; vector < 256; vector++) {
        uintptr_t handler = (uintptr_t)(vector == BENCH_IRQ ? irq_entry : fatal_entry);
        idt[vector] = (struct idt_gate) {
            .low = handler,
            .selector = 8,
            .attributes = 0x8e,
            .middle = handler >> 16,
            .high = handler >> 32,
        };
    }

    struct {
        uint16_t limit;
        uint64_t base;
    } __attribute__((packed)) descriptor = { sizeof(idt) - 1, (uintptr_t)idt };
    __asm__ volatile("lidt %0" ::"m"(descriptor) : "memory");
    descriptor.limit = sizeof(gdt) - 1;
    descriptor.base = (uintptr_t)gdt;
    __asm__ volatile("lgdt %0" ::"m"(descriptor) : "memory");
    *(volatile uint32_t *)0xfee000f0 = 0x1ff;
    *(volatile uint32_t *)0xfee00080 = 0;
    *(volatile uint32_t *)0xfee00320 = 0x10000;
    *(volatile uint32_t *)0xfee00350 = 0x10000;
    *(volatile uint32_t *)0xfee00360 = 0x10000;
    *(volatile uint32_t *)0xfee00370 = 0x10000;
    __asm__ volatile("sti" ::: "memory");
#ifdef QEMU_SELFTEST
    selftest();
#else
    bench_receiver(shared);
#endif
}
