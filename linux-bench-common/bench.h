/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#ifndef SHARED_ADDRESS
#define SHARED_ADDRESS 0x200000UL
#endif
#define GUEST_ADDRESS 0x10000UL
#define GUEST_RAM_SIZE 0x200000UL
#define BENCH_IRQ 64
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
    uint64_t relay;
    uint64_t entered;
    uint64_t exited;
    uint64_t resumed;
    uint64_t payload;
    uint64_t result;
} event_record;

typedef struct {
    _Alignas(64) _Atomic uint64_t command;
    uint64_t mode;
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
    _Alignas(64) _Atomic uint64_t calibration_request;
    _Atomic uint64_t calibration_response;
    uint64_t calibration_ticks;
    _Atomic uint64_t calibration_done;
    _Atomic uint64_t calibration_ready;
    event_record events[MAX_EVENTS];
} bench_shared;

_Static_assert(sizeof(bench_shared) < 0x200000, "shared MR too small");

static inline uint64_t bench_now(void)
{
    uint32_t low, high;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(low), "=d"(high)::"memory");
    return ((uint64_t)high << 32) | low;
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

void bench_receiver(bench_shared *shared);
