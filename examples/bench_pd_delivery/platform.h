/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once
#include <microkit.h>
#include "bench.h"

typedef struct {
    seL4_BootInfoHeader header;
    uint32_t value;
} bootinfo_tsc_freq_t;

static inline uint32_t bench_apic_id(void)
{
    uint32_t eax = 1, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    return ebx >> 24;
}

#if FREQUENCY_PROBE
#include "frequency.h"
_Static_assert(sizeof(bench_shared) <= FREQUENCY_OFFSET, "frequency state overlaps event journal");
_Static_assert(sizeof(frequency_state) < 0x1000, "frequency state exceeds reserved area");
#endif
