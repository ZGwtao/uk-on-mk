/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <microkit.h>
#include <stdint.h>
#include "../boot.h"
uintptr_t boot_tsc_info;
struct tsc_info {
    seL4_BootInfoHeader header;
    uint32_t mhz;
};
static void put(char ch)
{
    while (!(microkit_x86_ioport_read_8(0, 0x3fd) & 0x20)) {}
    microkit_x86_ioport_write_8(0, 0x3f8, ch);
}
static void text(const char *str)
{
    while (*str) {
        put(*str++);
    }
}
static void number(uint64_t value)
{
    char digits[21];
    unsigned n = 0;
    do {
        digits[n++] = '0' + value % 10;
        value /= 10;
    } while (value);
    while (n) {
        put(digits[--n]);
    }
}
static uint64_t now(void)
{
    unsigned low, high;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(low), "=d"(high)::"memory");
    return ((uint64_t)high << 32) | low;
}
void init(void)
{
    uint64_t hz = (uint64_t)((struct tsc_info *)boot_tsc_info)->mhz * 1000000;
    uint64_t deadline = now() + hz * 90;
    for (unsigned i = 0; i < BOOT_COUNT; i++) {
        volatile struct boot_record *record = (void *)(BOOT_SHARED + i * 4096);
        while (!record->magic) {
            if (now() > deadline) {
                text("BOOT|FAIL: timeout\n");
                return;
            }
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (!boot_record_valid(record)) {
            text("BOOT|FAIL: invalid record\n");
            return;
        }
    }
    text("BOOTMETA,pd,");
    number(hz);
    text(",");
    number(BOOT_COUNT);
    put('\n');
    for (unsigned i = 0; i < BOOT_COUNT; i++) {
        volatile struct boot_record *record = (void *)(BOOT_SHARED + i * 4096);
        text("BOOT,pd,");
        number(i + 1);
        put(',');
        number(record->end - record->start);
        put(',');
        number(hz);
        put(',');
        number(record->start);
        put(',');
        number(record->end);
        text(",0\n");
    }
    text("BOOT|PASS: fresh images reached main and allocator/RAMFS checks passed\n");
}
void notified(microkit_channel channel)
{
    (void)channel;
}
