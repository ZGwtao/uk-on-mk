/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "platform.h"

#if FREQUENCY_PROBE
void frequency_receiver_init(void);
void frequency_receiver_capture(void);
#endif

static bench_shared *shared = (bench_shared *)SHARED_ADDRESS;

void init(void)
{
    shared->start = bench_apic_id();
#if FREQUENCY_PROBE
    frequency_receiver_init();
#endif
}

void notified(microkit_channel channel)
{
#if FREQUENCY_PROBE
    if (channel == 1) {
        frequency_receiver_capture();
        return;
    }
#endif
    if (channel != 0) {
        atomic_store(&shared->error, 1);
        return;
    }

    bench_handler(shared);
}

void background(void)
{
    bench_receiver(shared);
}
