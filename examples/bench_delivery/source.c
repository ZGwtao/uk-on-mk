/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <microkit.h>
#include "bench.h"

bench_shared *shared = (bench_shared *)SHARED_ADDRESS;
uintptr_t uart_regs;
static uint64_t command;
static uint64_t frequency;

static void putc_raw(char c)
{
#if defined(BOARD_maaxboard) && !defined(CONFIG_PRINTING)
    volatile uint32_t *uart = (volatile uint32_t *)uart_regs;
    while (uart[0xb4 / 4] & (1U << 4)) {}
    uart[0x40 / 4] = c;
#else
    microkit_dbg_putc(c);
#endif
}

static void puts_raw(const char *text)
{
    while (*text) {
        putc_raw(*text++);
    }
}

static void number(uint64_t value)
{
    char buffer[21];
    unsigned index = sizeof(buffer);
    do {
        buffer[--index] = '0' + value % 10;
        value /= 10;
    } while (value);

    while (index < sizeof(buffer)) {
        putc_raw(buffer[index++]);
    }
}

static void field(uint64_t value)
{
    putc_raw(',');
    number(value);
}

static void fail(const char *reason)
{
    puts_raw("DELIVERY|FAIL: ");
    puts_raw(reason);
    puts_raw(" error=");
    number(atomic_load(&shared->error));
    puts_raw("\n");
    for (;;) {
        __asm__ volatile("wfe");
    }
}

static void wait_until(uint64_t deadline)
{
    while (bench_now() < deadline) {}
}

static void wait_counter(_Atomic uint64_t *counter, uint64_t expected)
{
    uint64_t deadline = bench_now() + 10 * frequency;
    while (atomic_load_explicit(counter, memory_order_acquire) != expected) {
        if (atomic_load(&shared->error) || bench_now() > deadline) {
            fail("receiver wait timed out or faulted");
        }
    }
}

static void publish(uint64_t sequence, uint64_t scheduled)
{
    if (sequence > MAX_EVENTS) {
        fail("event capacity exceeded");
    }

    event_record *event = &shared->events[sequence - 1];
    event->scheduled = scheduled;
    event->relay = 0;
    event->entered = 0;
    event->exited = 0;
    event->resumed = 0;
    event->payload = bench_payload(sequence);
    event->published = bench_now();
    atomic_store_explicit(&shared->published, sequence, memory_order_release);
    microkit_notify(0);
}

static void validate_event(event_record *event, uint64_t sequence, uint64_t work)
{
    uint64_t expected = bench_payload(sequence);
    for (uint64_t i = 0; i < work; i++) {
        expected = bench_mix(expected);
    }

    if (event->result != expected || event->entered < event->published) {
        fail("event payload or entry timestamp");
    }

    if (event->exited < event->entered || event->resumed < event->exited) {
        fail("event completion or resumption timestamp");
    }
}

static uint64_t apply_linear_map(const uint64_t columns[64], uint64_t value)
{
    uint64_t result = 0;
    unsigned bit = 0;
    while (value) {
        if (value & 1) {
            result ^= columns[bit];
        }

        value >>= 1;
        bit++;
    }

    return result;
}

static void validate_computation(void)
{
    /* Xorshift is linear over GF(2). Jump ahead in logarithmic time to verify
     * the entire interrupted computation without repeating the timed work. */
    uint64_t columns[64], squared[64];
    uint64_t steps = atomic_load(&shared->progress) * WORK_BATCH;
    uint64_t expected = 1;
    for (unsigned bit = 0; bit < 64; bit++) {
        columns[bit] = bench_mix(1ULL << bit);
    }

    while (steps) {
        if (steps & 1) {
            expected = apply_linear_map(columns, expected);
        }

        for (unsigned bit = 0; bit < 64; bit++) {
            squared[bit] = apply_linear_map(columns, columns[bit]);
        }

        for (unsigned bit = 0; bit < 64; bit++) {
            columns[bit] = squared[bit];
        }

        steps >>= 1;
    }

    if (atomic_load(&shared->checksum) != expected) {
        fail("ordinary computation corrupted by asynchronous delivery");
    }
}

static void dump_sample(unsigned repeat, uint64_t sequence, event_record *event)
{
    puts_raw("S");
    field(repeat);
    field(command);
    field(sequence);
    field(event->published - event->scheduled);
    field(event->entered - event->published);
    field(event->exited - event->entered);
    field(event->resumed - event->exited);
    putc_raw(',');
    if (event->relay >= event->published && event->relay <= event->entered) {
        number(event->relay - event->published);
    } else {
        puts_raw("-1");
    }

    putc_raw('\n');
}

static void run_case(unsigned repeat, unsigned mode, unsigned rate, unsigned work, bool output)
{
    uint64_t start, end, progress_start, progress_end, count, drained;
    uint64_t period = rate ? frequency / rate : 0;
    uint64_t duration = frequency * BENCH_DURATION_MS / 1000;
    unsigned stride = mode == MODE_RATE ? 16 : 1;

    atomic_store(&shared->published, 0);
    atomic_store(&shared->stop, 0);
    shared->mode = mode;
    shared->handler_work = work;
    atomic_store_explicit(&shared->command, ++command, memory_order_release);
    wait_counter(&shared->ready, command);
    /* Quiet computation after command handover prefaults and warms the loop. */
    wait_until(bench_now() + frequency / 1000);
    start = bench_now();
    progress_start = atomic_load(&shared->progress);
    shared->start = start;
    count = mode == MODE_LATENCY ? BENCH_SAMPLES : rate * BENCH_DURATION_MS / 1000;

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
            uint64_t scheduled = start + sequence * period;
            wait_until(scheduled);
            publish(sequence, scheduled);
        }

        wait_until(start + duration);
    }

    end = bench_now();
    progress_end = atomic_load(&shared->progress);
    atomic_store_explicit(&shared->stop, 1, memory_order_release);
    wait_counter(&shared->done, command);
    drained = bench_now();

    if (atomic_load(&shared->handled) != count || atomic_load(&shared->resumed) != count) {
        fail("lost event or missing ordinary resumption");
    }

    if (mode == MODE_BASELINE && progress_end <= progress_start) {
        fail("ordinary baseline made no progress");
    }

    for (uint64_t sequence = 1; sequence <= count; sequence++) {
        validate_event(&shared->events[sequence - 1], sequence, work);
    }

    validate_computation();
    if (!output) {
        return;
    }

    puts_raw("C");
    field(repeat);
    field(command);
    field(mode);
    field(rate);
    field(work);
    field(start);
    field(end);
    field(progress_end - progress_start);
    field(count);
    field(atomic_load(&shared->handled));
    field(atomic_load(&shared->resumed));
    field(atomic_load(&shared->callbacks));
    field(drained - end);
    field(stride);
    putc_raw('\n');
    for (uint64_t sequence = 1; sequence <= count; sequence += stride) {
        dump_sample(repeat, sequence, &shared->events[sequence - 1]);
    }
}

void init(void)
{
    frequency = bench_frequency();
    wait_counter(&shared->booted, 1);
    puts_raw("META,");
#if BACKEND_LR
    puts_raw("lr,");
#elif BACKEND_VM
    puts_raw("vm,");
#else
    puts_raw("pd,");
#endif
#if defined(BOARD_maaxboard)
    puts_raw("maaxboard,");
#else
    puts_raw("qemu_virt_aarch64,");
#endif
#if defined(CONFIG_DEBUG_BUILD)
    puts_raw("smp-debug,");
#else
    puts_raw("smp-benchmark,");
#endif
    number(frequency);
    field(WORK_BATCH);
    field(BENCH_REPEATS);
    uint64_t first = bench_now();
    uint64_t second = bench_now();
    field(second - first);
    putc_raw('\n');

    static const unsigned rates[] = { 1000, 10000, 50000 };
    static const unsigned work[] = { 0, 64 };
    for (unsigned repeat = 1; repeat <= BENCH_REPEATS; repeat++) {
        run_case(repeat, MODE_RATE, 1000, 0, false);
        run_case(repeat, MODE_BASELINE, 0, 0, true);
        for (unsigned cost = 0; cost < sizeof(work) / sizeof(work[0]); cost++) {
            run_case(repeat, MODE_LATENCY, 0, work[cost], true);
            for (unsigned rate = 0; rate < sizeof(rates) / sizeof(rates[0]); rate++) {
                run_case(repeat, MODE_RATE, rates[rate], work[cost], true);
            }
        }
    }

    puts_raw("DELIVERY|PASS: all sequences, payloads and resumptions verified\n");
}

void notified(microkit_channel ch)
{
    fail("unexpected source notification");
}
