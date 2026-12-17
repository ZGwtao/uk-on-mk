/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <microkit.h>
#include "bench.h"

void init(void)
{
}

void background(void)
{
    bench_ordinary((bench_shared *)SHARED_ADDRESS);
}

void notified(microkit_channel ch)
{
    bench_shared *shared = (bench_shared *)SHARED_ADDRESS;
    if (ch != 0) {
        atomic_store(&shared->error, 1);
        return;
    }

    bench_handler(shared);
}
