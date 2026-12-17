/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "host.h"
#include <errno.h>
#include <inttypes.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <cpuid.h>

bench_shared *shared;
pthread_t receiver_thread;
unsigned receiver_cpu;
unsigned source_cpu;
uint64_t frequency;
static uint64_t command;
static int64_t receiver_offset;
static uint64_t offset_bound;
static unsigned duration_ms = 100;
static unsigned samples = 512;
static unsigned repeats = 3;

void fail(const char *message)
{
    fprintf(stderr, "DELIVERY|FAIL: %s (errno=%d: %s)\n", message, errno, strerror(errno));
    if (shared) {
        atomic_store(&shared->error, 1);
    }

    exit(EXIT_FAILURE);
}

void pin_cpu(unsigned cpu)
{
    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(cpu, &mask);
    if (sched_setaffinity(0, sizeof(mask), &mask)) {
        fail("sched_setaffinity");
    }
}

static uint64_t monotonic_ns(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &now)) {
        fail("clock_gettime");
    }

    return (uint64_t)now.tv_sec * 1000000000ULL + now.tv_nsec;
}

static uint64_t measure_frequency(void)
{
    uint64_t estimates[3];
    for (unsigned i = 0; i < 3; i++) {
        uint64_t start_ns = monotonic_ns();
        uint64_t start = bench_now();
        while (monotonic_ns() - start_ns < 50000000) {}

        uint64_t end = bench_now();
        uint64_t end_ns = monotonic_ns();
        estimates[i] = (uint64_t)((__uint128_t)(end - start) * 1000000000 / (end_ns - start_ns));
    }

    for (unsigned i = 0; i < 3; i++) {
        for (unsigned j = i + 1; j < 3; j++) {
            if (estimates[i] > estimates[j]) {
                uint64_t temporary = estimates[i];
                estimates[i] = estimates[j];
                estimates[j] = temporary;
            }
        }
    }

    return estimates[1];
}

static void wait_until(uint64_t deadline)
{
    while (bench_now() < deadline) {
        __asm__ volatile("pause");
    }
}

static void wait_counter(_Atomic uint64_t *counter, uint64_t expected)
{
    uint64_t deadline = bench_now() + 5 * frequency;
    while (atomic_load_explicit(counter, memory_order_acquire) != expected) {
        if (atomic_load(&shared->error) || bench_now() > deadline) {
            fail("receiver failed or wait exceeded five seconds");
        }

        __asm__ volatile("pause");
    }
}

static int64_t calibrate_offset(unsigned round)
{
    uint64_t minimum = UINT64_MAX;
    int64_t best = 0;
    for (unsigned i = 1; i <= 256; i++) {
        uint64_t request = round * 256ULL + i;
        uint64_t before = bench_now();
        atomic_store_explicit(&shared->calibration_request, request, memory_order_release);
        wait_counter(&shared->calibration_response, request);
        uint64_t after = bench_now();
        if (after - before < minimum) {
            minimum = after - before;
            best = (int64_t)(before + minimum / 2 - shared->calibration_ticks);
        }
    }

    offset_bound = minimum / 2 + 1;
    printf("CLOCK,%u,host_minus_receiver_ticks,%" PRId64 ",bound_ticks,%" PRIu64 "\n", round, best, offset_bound);
    return best;
}

static void publish(uint64_t sequence, uint64_t scheduled)
{
    event_record *event = &shared->events[sequence - 1];
    event->scheduled = scheduled;
    event->payload = bench_payload(sequence);
    event->published = bench_now();
    atomic_store_explicit(&shared->published, sequence, memory_order_release);
    backend_deliver();
}

static uint64_t apply_map(const uint64_t columns[64], uint64_t value)
{
    uint64_t result = 0;
    for (unsigned bit = 0; value; bit++, value >>= 1) {
        if (value & 1) {
            result ^= columns[bit];
        }
    }

    return result;
}

static void validate_computation(void)
{
    uint64_t columns[64], squared[64];
    uint64_t steps = atomic_load(&shared->progress) * WORK_BATCH;
    uint64_t expected = 1;
    for (unsigned bit = 0; bit < 64; bit++) {
        columns[bit] = bench_mix(1ULL << bit);
    }

    while (steps) {
        if (steps & 1) {
            expected = apply_map(columns, expected);
        }

        for (unsigned bit = 0; bit < 64; bit++) {
            squared[bit] = apply_map(columns, columns[bit]);
        }

        memcpy(columns, squared, sizeof(columns));
        steps >>= 1;
    }

    if (atomic_load(&shared->checksum) != expected) {
        fail("ordinary computation corrupted across asynchronous delivery");
    }
}

static void validate_events(uint64_t count, unsigned work)
{
    if (atomic_load(&shared->handled) != count || atomic_load(&shared->resumed) != count) {
        fail("lost event or missing resumption");
    }

    for (uint64_t sequence = 1; sequence <= count; sequence++) {
        event_record *event = &shared->events[sequence - 1];
        uint64_t expected = bench_payload(sequence);
        for (unsigned i = 0; i < work; i++) {
            expected = bench_mix(expected);
        }

        int64_t entry = (int64_t)(event->entered - event->published) + receiver_offset;
        if (event->result != expected || entry < -(int64_t)offset_bound) {
            fail("payload or clock alignment validation");
        }

        if (event->exited < event->entered || event->resumed < event->exited) {
            fail("completion or resumption timestamp ordering");
        }
    }

    validate_computation();
}

static void run_case(unsigned repeat, unsigned mode, unsigned rate, unsigned work, bool output)
{
    unsigned stride = mode == MODE_RATE ? 16 : 1;
    uint64_t period = rate ? frequency / rate : 0;
    uint64_t duration = frequency * duration_ms / 1000;
    uint64_t count = mode == MODE_LATENCY ? samples : (uint64_t)rate * duration_ms / 1000;
    memset(shared->events, 0, sizeof(shared->events));
    atomic_store(&shared->published, 0);
    atomic_store(&shared->stop, 0);
    shared->mode = mode;
    shared->handler_work = work;
    atomic_store_explicit(&shared->command, ++command, memory_order_release);
    wait_counter(&shared->ready, command);
    wait_until(bench_now() + frequency / 1000);
#if FREQUENCY_PROBE
    if (mode == MODE_BASELINE) {
        frequency_source_sample();
    }
#endif
    uint64_t start = bench_now();
    uint64_t progress_start = atomic_load(&shared->progress);
    if (mode == MODE_LATENCY) {
        uint64_t scheduled = start;
        for (uint64_t sequence = 1; sequence <= count; sequence++) {
            wait_until(scheduled);
            publish(sequence, scheduled);
            wait_counter(&shared->resumed, sequence);
            scheduled = bench_now() + frequency / 10000;
        }
    } else {
        for (uint64_t sequence = 1; sequence <= count; sequence++) {
            wait_until(start + sequence * period);
            publish(sequence, start + sequence * period);
        }

        wait_until(start + duration);
    }

    uint64_t end = bench_now();
    uint64_t progress_end = atomic_load(&shared->progress);
#if FREQUENCY_PROBE
    if (mode == MODE_BASELINE) {
        frequency_source_sample();
    }
#endif
    atomic_store_explicit(&shared->stop, 1, memory_order_release);
    wait_counter(&shared->done, command);
    uint64_t drained = bench_now();
    validate_events(count, work);
    if (mode == MODE_BASELINE && progress_end <= progress_start) {
        fail("baseline made no progress");
    }

    if (!output) {
        return;
    }

#if FREQUENCY_PROBE
    if (mode == MODE_BASELINE) {
        frequency_source_dump(repeat, command);
    }
#endif
    printf("C,%u,%" PRIu64 ",%u,%u,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
           ",%" PRIu64 ",%u\n",
           repeat, command, mode, rate, work, start, end, progress_end - progress_start, count,
           atomic_load(&shared->handled), atomic_load(&shared->resumed), atomic_load(&shared->callbacks), drained - end,
           stride);
    for (uint64_t sequence = 1; sequence <= count; sequence += stride) {
        event_record *event = &shared->events[sequence - 1];
        int64_t entry = (int64_t)(event->entered - event->published) + receiver_offset;
        printf("S,%u,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRId64 ",%" PRIu64 ",%" PRIu64 ",-1\n", repeat, command,
               sequence, event->published - event->scheduled, entry, event->exited - event->entered,
               event->resumed - event->exited);
    }
}

static unsigned argument(const char *text)
{
    char *end;
    errno = 0;
    unsigned long value = strtoul(text, &end, 10);
    if (errno || !*text) {
        fail("invalid numeric argument");
    }

    if (*end || value > 1000000) {
        fail("numeric argument out of range");
    }

    return value;
}

static void check_options(void)
{
    if (receiver_cpu == source_cpu || receiver_cpu >= CPU_SETSIZE) {
        fail("receiver and source need distinct allowed CPUs");
    }

    if (source_cpu >= CPU_SETSIZE || !duration_ms) {
        fail("invalid source CPU or duration");
    }

    if (!samples || samples > MAX_EVENTS) {
        fail("sample count out of range");
    }

    if (!repeats || repeats > 100) {
        fail("repeat count out of range");
    }

    if ((uint64_t)50000 * duration_ms / 1000 > MAX_EVENTS) {
        fail("duration exceeds journal capacity at 50k events/s");
    }
}

static void *receiver_main(void *unused)
{
    (void)unused;
    pin_cpu(receiver_cpu);
#if FREQUENCY_PROBE
    frequency_receiver_prepare();
#endif
    backend_receiver();
    fail("receiver unexpectedly returned");
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc < 3 || argc > 6) {
        fprintf(stderr, "Usage: %s RECEIVER_CPU SOURCE_CPU [DURATION_MS=100] [SAMPLES=512] [REPEATS=3]\n", argv[0]);
        return EXIT_FAILURE;
    }

    receiver_cpu = argument(argv[1]);
    source_cpu = argument(argv[2]);
    if (argc > 3) {
        duration_ms = argument(argv[3]);
    }

    if (argc > 4) {
        samples = argument(argv[4]);
    }

    if (argc > 5) {
        repeats = argument(argv[5]);
    }

    check_options();
    unsigned eax, ebx, ecx, edx;
    if (!__get_cpuid(0x80000007, &eax, &ebx, &ecx, &edx) || !(edx & (1U << 8))) {
        fail("invariant TSC required");
    }

    pin_cpu(source_cpu);
    frequency = measure_frequency();
    shared = mmap(NULL, 0x200000, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (shared == MAP_FAILED) {
        shared = NULL;
        fail("shared mmap");
    }

    memset(shared, 0, 0x200000);
    backend_setup();
#if FREQUENCY_PROBE
    frequency_source_setup();
#endif
    fflush(NULL);
    int thread_error = pthread_create(&receiver_thread, NULL, receiver_main, NULL);
    if (thread_error) {
        errno = thread_error;
        fail("pthread_create receiver");
    }

    wait_counter(&shared->calibration_ready, 1);
    int64_t first_offset = calibrate_offset(0);
    uint64_t first_bound = offset_bound;
    wait_until(bench_now() + frequency / 20);
    receiver_offset = calibrate_offset(1);
    uint64_t drift = first_offset > receiver_offset ? first_offset - receiver_offset : receiver_offset - first_offset;
    if (drift > first_bound + offset_bound + frequency / 1000000) {
        fail("receiver TSC offset unstable over 50ms");
    }

    atomic_store_explicit(&shared->calibration_done, 1, memory_order_release);
    wait_counter(&shared->booted, 1);
    struct utsname system;
    uname(&system);
    uint64_t read_first = bench_now();
    uint64_t read_second = bench_now();
    printf("META,%s,%s,linux,%" PRIu64 ",%u,%u,%" PRIu64 "\n", backend_name, system.machine, frequency, WORK_BATCH,
           repeats, read_second - read_first);
    printf("HOST,%s,%s,%s,receiver_cpu,%u,source_cpu,%u,duration_ms,%u,samples,%u\n", system.sysname, system.release,
           system.nodename, receiver_cpu, source_cpu, duration_ms, samples);
    printf("CLOCK_FINAL,offset_ticks,%" PRId64 ",bound_ticks,%" PRIu64 ",drift_ticks,%" PRIu64 "\n", receiver_offset,
           offset_bound, drift);
    backend_describe();
#if FREQUENCY_PROBE
    frequency_source_metadata();
#endif
    static const unsigned rates[] = { 1000, 10000, 50000 };
    for (unsigned repeat = 1; repeat <= repeats; repeat++) {
        run_case(repeat, MODE_RATE, 1000, 0, false);
        run_case(repeat, MODE_BASELINE, 0, 0, true);
#if FREQUENCY_PROBE
        continue;
#endif
        for (unsigned work = 0; work <= 64; work += 64) {
            run_case(repeat, MODE_LATENCY, 0, work, true);
            for (unsigned i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
                run_case(repeat, MODE_RATE, rates[i], work, true);
            }
        }
    }

    uint64_t initial_bound = offset_bound;
    int64_t final_offset = calibrate_offset(2);
    uint64_t final_drift = receiver_offset > final_offset ? receiver_offset - final_offset
                                                          : final_offset - receiver_offset;
    if (final_drift > initial_bound + offset_bound + frequency / 1000000) {
        fail("receiver TSC offset drifted over experiment");
    }

    puts("DELIVERY|PASS: all sequences, payloads and resumptions verified");
    return EXIT_SUCCESS;
}
