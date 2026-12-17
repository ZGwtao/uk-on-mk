/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <microkit.h>
#include "platform.h"
#if FREQUENCY_PROBE
#include "frequency.h"
static frequency_state *frequency_probe = (frequency_state *)FREQUENCY_ADDRESS;
static uint64_t frequency_request;
#endif

bench_shared *shared = (bench_shared *)SHARED_ADDRESS;
bootinfo_tsc_freq_t *bootinfo_tsc_freq;
static int64_t receiver_offset;
static uint64_t offset_bound;
static uint64_t command;
static uint64_t frequency;

static void serial_init(void)
{
#if defined(CONFIG_PRINTING)
    return;
#endif
    /* Benchmark kernels do not initialise a debug console. Establish 115200
     * 8N1 explicitly rather than relying on firmware/GRUB UART state. */
    microkit_x86_ioport_write_8(0, 0x3f9, 0);
    microkit_x86_ioport_write_8(0, 0x3fb, 0x80);
    microkit_x86_ioport_write_8(0, 0x3f8, 1);
    microkit_x86_ioport_write_8(0, 0x3f9, 0);
    microkit_x86_ioport_write_8(0, 0x3fb, 3);
    microkit_x86_ioport_write_8(0, 0x3fa, 7);
    microkit_x86_ioport_write_8(0, 0x3fc, 3);
}

static void putc_raw(char c)
{
#if defined(CONFIG_PRINTING)
    microkit_dbg_putc(c);
    return;
#endif
    while (!(microkit_x86_ioport_read_8(0, 0x3fd) & 0x20)) {}

    microkit_x86_ioport_write_8(0, 0x3f8, c);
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

static void signed_number(int64_t value)
{
    if (value < 0) {
        putc_raw('-');
        number(-value);
    } else {
        number(value);
    }
}

static void fail(const char *reason)
{
    puts_raw("DELIVERY|FAIL: ");
    puts_raw(reason);
    puts_raw(" error=");
    number(atomic_load(&shared->error));
    puts_raw("\n");
    for (;;) {
        __asm__ volatile("pause");
    }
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
            fail("receiver wait timed out or faulted");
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
    puts_raw("CLOCK,");
    number(round);
    puts_raw(",host_minus_receiver_ticks,");
    signed_number(best);
    puts_raw(",bound_ticks,");
    number(offset_bound);
    putc_raw('\n');
    return best;
}

#if FREQUENCY_PROBE
static void frequency_sample(uint64_t operation)
{
    frequency_probe->operation = operation;
    atomic_store_explicit(&frequency_probe->request, ++frequency_request, memory_order_release);
    microkit_notify(1);
    wait_counter(&frequency_probe->acknowledged, frequency_request);
}

static void frequency_dump_snapshot(const frequency_snapshot *snapshot)
{
    field(snapshot->before);
    field(snapshot->after);
    field(snapshot->aperf);
    field(snapshot->mperf);
    field(snapshot->cycles);
    field(snapshot->reference);
    field(snapshot->progress);
    field(snapshot->enabled);
    field(snapshot->running);
}

static void frequency_dump(unsigned repeat)
{
    puts_raw("F");
    field(repeat);
    field(command);
    frequency_dump_snapshot(&frequency_probe->snapshot[0]);
    frequency_dump_snapshot(&frequency_probe->snapshot[1]);
    putc_raw('\n');
}

static void frequency_metadata(void)
{
    puts_raw("FMETA,sel4-pd");
    field(frequency_probe->supported);
    field(frequency_probe->width);
    field(frequency_probe->nominal_hz);
    field(frequency_probe->apic);
    field(frequency_probe->hwp_supported);
    field(frequency_probe->hwp_enabled);
    field(frequency_probe->hwp_request);
    field(frequency_probe->perf_control);
    field(frequency_probe->perf_status);
    field(frequency_probe->misc_enable);
    putc_raw('\n');
}
#endif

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

    int64_t entry = (int64_t)(event->entered - event->published) + receiver_offset;
    if (event->result != expected || entry < -(int64_t)offset_bound) {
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
    int64_t entry = (int64_t)(event->entered - event->published) + receiver_offset;
    putc_raw(',');
    if (entry < 0) {
        putc_raw('-');
        number(-entry);
    } else {
        number(entry);
    }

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
#if FREQUENCY_PROBE
    if (mode == MODE_BASELINE) {
        frequency_sample(1);
    }
#endif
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
#if FREQUENCY_PROBE
    if (mode == MODE_BASELINE) {
        frequency_sample(1);
    }
#endif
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

#if FREQUENCY_PROBE
    if (mode == MODE_BASELINE) {
        frequency_dump(repeat);
    }
#endif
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
    serial_init();
#if FREQUENCY_PROBE
    atomic_store_explicit(&frequency_probe->serial_ready, 1, memory_order_release);
#endif
    if (!bootinfo_tsc_freq->header.len || !bootinfo_tsc_freq->value) {
        fail("missing kernel TSC frequency bootinfo");
    }

    frequency = (uint64_t)bootinfo_tsc_freq->value * 1000000;
    wait_counter(&shared->calibration_ready, 1);
    int64_t initial_offset = calibrate_offset(0);
    uint64_t initial_bound = offset_bound;
    wait_until(bench_now() + frequency / 20);
    receiver_offset = calibrate_offset(1);
    uint64_t drift = initial_offset > receiver_offset ? initial_offset - receiver_offset
                                                      : receiver_offset - initial_offset;
    if (drift > initial_bound + offset_bound + frequency / 1000000) {
        fail("cross-core TSC offset unstable");
    }

    atomic_store_explicit(&shared->calibration_done, 1, memory_order_release);
    wait_counter(&shared->booted, 1);
    puts_raw("CLOCK_FINAL,offset_ticks,");
    signed_number(receiver_offset);
    puts_raw(",bound_ticks,");
    number(offset_bound);
    puts_raw(",drift_ticks,");
    number(drift);
    putc_raw('\n');
    puts_raw("CPUS,receiver_index,");
    number(RECEIVER_CPU);
    puts_raw(",receiver_apic,");
    number(shared->start);
    puts_raw(",source_index,");
    number(SOURCE_CPU);
    puts_raw(",source_apic,");
    number(bench_apic_id());
    putc_raw('\n');
    puts_raw("META,pd,x86_64_generic,");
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

#if FREQUENCY_PROBE
    frequency_metadata();
#endif
    static const unsigned rates[] = { 1000, 10000, 50000 };
    static const unsigned work[] = { 0, 64 };
    for (unsigned repeat = 1; repeat <= BENCH_REPEATS; repeat++) {
        run_case(repeat, MODE_RATE, 1000, 0, false);
        run_case(repeat, MODE_BASELINE, 0, 0, true);
#if FREQUENCY_PROBE
        continue;
#endif
        for (unsigned cost = 0; cost < sizeof(work) / sizeof(work[0]); cost++) {
            run_case(repeat, MODE_LATENCY, 0, work[cost], true);
            for (unsigned rate = 0; rate < sizeof(rates) / sizeof(rates[0]); rate++) {
                run_case(repeat, MODE_RATE, rates[rate], work[cost], true);
            }
        }
    }

#if FREQUENCY_PROBE
    frequency_sample(2);
#endif
    uint64_t previous_bound = offset_bound;
    int64_t final_offset = calibrate_offset(2);
    uint64_t final_drift = receiver_offset > final_offset ? receiver_offset - final_offset
                                                          : final_offset - receiver_offset;
    if (final_drift > previous_bound + offset_bound + frequency / 1000000) {
        fail("cross-core TSC drift over experiment");
    }

    puts_raw("DELIVERY|PASS: all sequences, payloads and resumptions verified\n");
}

void notified(microkit_channel ch)
{
    (void)ch;
    fail("unexpected source notification");
}
