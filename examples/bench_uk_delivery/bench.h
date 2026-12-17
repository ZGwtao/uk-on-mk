/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#define SHARED_ADDRESS 0x60000000UL
#define GUEST_ADDRESS 0x40000000UL
#define GUEST_RAM_SIZE 0x8000000UL
#if defined(__x86_64__)
#define BENCH_IRQ 32
#define BENCH_VECTOR (BENCH_IRQ + 32)
#else
#define BENCH_IRQ 40
#endif
#define MAX_EVENTS 16384
#define WORK_BATCH 64

#ifndef BENCH_SAMPLES
#define BENCH_SAMPLES 32
#endif
#ifndef BENCH_DURATION_MS
#define BENCH_DURATION_MS 20
#endif
#ifndef BENCH_REPEATS
#define BENCH_REPEATS 1
#endif

enum bench_mode { MODE_BASELINE, MODE_LATENCY, MODE_RATE };

typedef struct {
    uint64_t scheduled;
    uint64_t published;
    _Atomic uint64_t relay;
    uint64_t entered;
    uint64_t exited;
    uint64_t resumed;
    uint64_t payload;
    uint64_t result;
    uint64_t bottom_start;
    uint64_t bottom_end;
} event_record;

typedef struct {
    _Alignas(64) _Atomic uint64_t command;
    uint64_t mode;
    uint64_t workload;
    _Atomic uint64_t bottom_done;
    _Atomic uint64_t mask_test;
    _Atomic uint64_t log_length;
    char log[8192];
    uint64_t handler_work;
    uint64_t start;
    _Atomic uint64_t stop;
    _Alignas(64) _Atomic uint64_t published;
    _Alignas(64) _Atomic uint64_t ready;
    _Atomic uint64_t done;
    _Alignas(64) _Atomic uint64_t handled;
    _Alignas(64) _Atomic uint64_t resumed;
    _Alignas(64) _Atomic uint64_t progress;
    _Atomic uint64_t callbacks;
    _Atomic uint64_t checksum;
    _Atomic uint64_t error;
    _Atomic uint64_t booted;
    event_record events[MAX_EVENTS];
    _Atomic uint64_t clock_hz;
    _Atomic uint64_t clock_request;
    _Atomic uint64_t clock_ack;
    _Atomic uint64_t clock_tick;
    _Atomic int64_t clock_offset;
    _Atomic uint64_t host_finished;

} bench_shared;

_Static_assert(sizeof(bench_shared) < 0x180000, "journal overlaps frequency probe reservation");

static inline uint64_t bench_raw_now(void)
{
    uint64_t ticks;
#if defined(__x86_64__)
    uint32_t low, high;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(low), "=d"(high)::"memory");
    ticks = ((uint64_t)high << 32) | low;
#else
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(ticks)::"memory");
#endif
    return ticks;
}

static inline uint64_t bench_now(void)
{
#if defined(__x86_64__) && !defined(BENCH_SOURCE)
    bench_shared *state = (void *)SHARED_ADDRESS;
    return bench_raw_now() - atomic_load_explicit(&state->clock_offset, memory_order_relaxed);
#else
    return bench_raw_now();
#endif
}

static inline void bench_clock_respond(bench_shared *state)
{
#if defined(__x86_64__)
    uint64_t request = atomic_load_explicit(&state->clock_request, memory_order_acquire);
    if (request != atomic_load_explicit(&state->clock_ack, memory_order_relaxed)) {
        atomic_store(&state->clock_tick, bench_raw_now());
        atomic_store_explicit(&state->clock_ack, request, memory_order_release);
    }
#endif
}

static inline uint64_t bench_frequency(void)
{
    uint64_t hz;
#if defined(__x86_64__)
    hz = atomic_load(&((bench_shared *)SHARED_ADDRESS)->clock_hz);
#else
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
#endif
    return hz;
}

static inline uint64_t bench_mix(uint64_t value)
{
    value ^= value << 13;
    value ^= value >> 7;
    value ^= value << 17;
    return value;
}

static inline uint64_t bench_payload(uint64_t sequence)
{
    return 0x1234567800000000ULL | sequence;
}

void bench_handler(bench_shared *shared);
void bench_ordinary(bench_shared *shared);
