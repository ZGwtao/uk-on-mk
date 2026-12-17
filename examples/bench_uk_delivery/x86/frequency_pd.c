/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <microkit.h>
#include "bench.h"
#include "frequency.h"

static frequency_state *state = (frequency_state *)FREQUENCY_ADDRESS;
static uint64_t saved_global, saved_control, saved_cycles, saved_reference;

void frequency_receiver_init(void)
{
    while (!atomic_load_explicit(&state->serial_ready, memory_order_acquire)) {
        __asm__ volatile("pause");
    }

    microkit_dbg_puts("FREQ|capabilities\n");
    frequency_capabilities(state);
    if (!state->supported) {
        return;
    }

    microkit_dbg_puts("FREQ|read PERF_CTL\n");
    state->perf_control = seL4_X86DangerousRDMSR(0x199);
    microkit_dbg_puts("FREQ|read PERF_STATUS\n");
    state->perf_status = seL4_X86DangerousRDMSR(0x198);
    microkit_dbg_puts("FREQ|read MISC_ENABLE\n");
    state->misc_enable = seL4_X86DangerousRDMSR(0x1a0);
    if (state->hwp_supported) {
        microkit_dbg_puts("FREQ|read PM_ENABLE\n");
        state->hwp_enabled = seL4_X86DangerousRDMSR(0x770);
        if (state->hwp_enabled & 1) {
            microkit_dbg_puts("FREQ|read HWP_REQUEST\n");
            state->hwp_request = seL4_X86DangerousRDMSR(0x774);
        }
    }

    microkit_dbg_puts("FREQ|read GLOBAL_CONTROL\n");
    saved_global = seL4_X86DangerousRDMSR(MSR_GLOBAL_CONTROL);
    microkit_dbg_puts("FREQ|read FIXED_CONTROL\n");
    saved_control = seL4_X86DangerousRDMSR(MSR_FIXED_CONTROL);
    microkit_dbg_puts("FREQ|read FIXED_CYCLES\n");
    saved_cycles = seL4_X86DangerousRDMSR(MSR_FIXED_CYCLES);
    microkit_dbg_puts("FREQ|read FIXED_REFERENCE\n");
    saved_reference = seL4_X86DangerousRDMSR(MSR_FIXED_REFERENCE);
    /* This dedicated seL4 experiment owns fixed counters1/2. Count both user
     * and kernel cycles of this logical CPU, with no PMI or sibling counting.
     * No power-management MSR is written. */
    uint64_t mask = (1ULL << 33) | (1ULL << 34);
    microkit_dbg_puts("FREQ|configure counters\n");
    seL4_X86DangerousWRMSR(MSR_GLOBAL_CONTROL, saved_global & ~mask);
    seL4_X86DangerousWRMSR(MSR_FIXED_CYCLES, 0);
    seL4_X86DangerousWRMSR(MSR_FIXED_REFERENCE, 0);
    seL4_X86DangerousWRMSR(MSR_FIXED_CONTROL, (saved_control & ~0xff0ULL) | 0x330);
    seL4_X86DangerousWRMSR(MSR_GLOBAL_CONTROL, saved_global | mask);
    microkit_dbg_puts("FREQ|counters ready\n");
}

void frequency_receiver_capture(void)
{
    uint64_t request = atomic_load_explicit(&state->request, memory_order_acquire);
    if (!state->supported) {
        atomic_store_explicit(&state->acknowledged, request, memory_order_release);
        return;
    }

    if (state->operation == 2) {
        uint64_t mask = (1ULL << 33) | (1ULL << 34);
        seL4_X86DangerousWRMSR(MSR_GLOBAL_CONTROL, saved_global & ~mask);
        seL4_X86DangerousWRMSR(MSR_FIXED_CONTROL, saved_control);
        seL4_X86DangerousWRMSR(MSR_FIXED_CYCLES, saved_cycles);
        seL4_X86DangerousWRMSR(MSR_FIXED_REFERENCE, saved_reference);
        seL4_X86DangerousWRMSR(MSR_GLOBAL_CONTROL, saved_global);
    } else {
        frequency_snapshot *snapshot = &state->snapshot[(request - 1) & 1];
        bench_shared *shared = (bench_shared *)SHARED_ADDRESS;
        snapshot->before = bench_now();
        snapshot->aperf = seL4_X86DangerousRDMSR(MSR_APERF);
        snapshot->mperf = seL4_X86DangerousRDMSR(MSR_MPERF);
        snapshot->cycles = seL4_X86DangerousRDMSR(MSR_FIXED_CYCLES);
        snapshot->reference = seL4_X86DangerousRDMSR(MSR_FIXED_REFERENCE);
        snapshot->after = bench_now();
        snapshot->progress = atomic_load_explicit(&shared->progress, memory_order_relaxed);
    }

    atomic_store_explicit(&state->acknowledged, request, memory_order_release);
}
