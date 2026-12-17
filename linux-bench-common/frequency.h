/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once
#include <stdatomic.h>
#include <stdint.h>

#define FREQUENCY_OFFSET 0x180000UL
#define FREQUENCY_ADDRESS (SHARED_ADDRESS + FREQUENCY_OFFSET)
#define MSR_MPERF 0xe7
#define MSR_APERF 0xe8
#define MSR_FIXED_CYCLES 0x30a
#define MSR_FIXED_REFERENCE 0x30b
#define MSR_FIXED_CONTROL 0x38d
#define MSR_GLOBAL_CONTROL 0x38f

typedef struct {
    uint64_t before, after;
    uint64_t aperf, mperf;
    uint64_t cycles, reference;
    uint64_t progress;
    uint64_t enabled, running;
} frequency_snapshot;

typedef struct {
    _Alignas(64) _Atomic uint64_t request;
    _Atomic uint64_t acknowledged;
    _Atomic uint64_t serial_ready;
    uint64_t operation;
    uint64_t supported, error, width;
    uint64_t nominal_hz, apic;
    uint64_t hwp_supported, hwp_enabled, hwp_request;
    uint64_t perf_control, perf_status, misc_enable;
    frequency_snapshot snapshot[2];
} frequency_state;

static inline void frequency_cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
    *a = leaf;
    *c = 0;
    __asm__ volatile("cpuid" : "+a"(*a), "=b"(*b), "+c"(*c), "=d"(*d));
}

static inline void frequency_capabilities(frequency_state *state)
{
    uint32_t a, b, c, d;
    frequency_cpuid(0, &a, &b, &c, &d);
    uint32_t maximum = a;
    if (b != 0x756e6547 || d != 0x49656e69) {
        return;
    }

    if (c != 0x6c65746e || maximum < 0xa) {
        return;
    }

    frequency_cpuid(6, &a, &b, &c, &d);
    if (!(c & 1)) {
        return;
    }

    state->hwp_supported = (a >> 7) & 1;
    frequency_cpuid(0xa, &a, &b, &c, &d);
    if ((d & 31) < 3) {
        return;
    }

    state->width = (d >> 5) & 255;
    if (!state->width || state->width > 64) {
        return;
    }

    if (maximum >= 0x16) {
        frequency_cpuid(0x16, &a, &b, &c, &d);
        state->nominal_hz = (uint64_t)(a & 65535) * 1000000;
    }

    frequency_cpuid(1, &a, &b, &c, &d);
    state->apic = b >> 24;
    state->supported = 1;
}
