/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "bench.h"

void bench_handler(bench_shared *shared)
{
    uint64_t handled = atomic_load_explicit(&shared->handled, memory_order_relaxed);
    uint64_t available = atomic_load_explicit(&shared->published, memory_order_acquire);
    atomic_fetch_add_explicit(&shared->callbacks, 1, memory_order_relaxed);

    while (handled < available) {
        event_record *event = &shared->events[handled];
        uint64_t value = event->payload;
        event->entered = bench_now();
        for (uint64_t i = 0; i < shared->handler_work; i++) {
            value = bench_mix(value);
        }

        event->result = value;
        event->exited = bench_now();
        atomic_store_explicit(&shared->handled, ++handled, memory_order_release);
    }
}

static void record_resumption(bench_shared *shared)
{
    uint64_t handled = atomic_load_explicit(&shared->handled, memory_order_acquire);
    uint64_t resumed = atomic_load_explicit(&shared->resumed, memory_order_relaxed);
    if (resumed == handled) {
        return;
    }

    uint64_t now = bench_now();
    while (resumed < handled) {
        shared->events[resumed++].resumed = now;
    }

    atomic_store_explicit(&shared->resumed, resumed, memory_order_release);
}

static void calibration_step(bench_shared *shared)
{
    uint64_t request = atomic_load_explicit(&shared->calibration_request, memory_order_acquire);
    uint64_t previous = atomic_load_explicit(&shared->calibration_response, memory_order_relaxed);
    if (request != previous) {
        shared->calibration_ticks = bench_now();
        atomic_store_explicit(&shared->calibration_response, request, memory_order_release);
    }
}

void bench_ordinary(bench_shared *shared)
{
    uint64_t previous = 0;
    atomic_store_explicit(&shared->booted, 1, memory_order_release);
    for (;;) {
        uint64_t command = atomic_load_explicit(&shared->command, memory_order_acquire);
        if (command == previous) {
            calibration_step(shared);
            continue;
        }

        uint64_t checksum = 1;
        atomic_store(&shared->handled, 0);
        atomic_store(&shared->resumed, 0);
        atomic_store(&shared->progress, 0);
        atomic_store(&shared->callbacks, 0);
        atomic_store_explicit(&shared->ready, command, memory_order_release);
        while (atomic_load_explicit(&shared->stop, memory_order_acquire) == 0) {
            for (unsigned i = 0; i < WORK_BATCH; i++) {
                checksum = bench_mix(checksum);
            }

            atomic_fetch_add_explicit(&shared->progress, 1, memory_order_relaxed);
            record_resumption(shared);
        }

        while (atomic_load(&shared->resumed) != atomic_load(&shared->published)) {
            record_resumption(shared);
        }

        atomic_store(&shared->checksum, checksum);
        atomic_store_explicit(&shared->done, command, memory_order_release);
        previous = command;
    }
}

void bench_receiver(bench_shared *shared)
{
    atomic_store_explicit(&shared->calibration_ready, 1, memory_order_release);
    while (!atomic_load_explicit(&shared->calibration_done, memory_order_acquire)) {
        calibration_step(shared);
    }

    bench_ordinary(shared);
}
