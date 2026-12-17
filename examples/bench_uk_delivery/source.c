/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#if BENCH_LINUX_HOST
#include "x86/host.h"
#else
#include <microkit.h>
#endif
#include "bench.h"

bench_shared *shared = (bench_shared *)SHARED_ADDRESS;
uintptr_t uart_regs;
static uint64_t command;
static uint64_t frequency;
static unsigned workload;
#if FREQUENCY_PROBE
#include "x86/frequency.h"
static frequency_state *frequency_probe = (frequency_state *)FREQUENCY_ADDRESS;
static uint64_t frequency_request;
#if BENCH_LINUX_HOST
void frequency_host_setup(void);
void frequency_host_capture(void);
#endif
#endif

static void putc_raw(char c)
{
#if BENCH_LINUX_HOST
    putchar(c);
#elif defined(__x86_64__) && !defined(CONFIG_PRINTING)
    while (!(microkit_x86_ioport_read_8(0, 0x3fd) & 0x20)) {}
    microkit_x86_ioport_write_8(0, 0x3f8, c);
#elif defined(BOARD_maaxboard) && !defined(CONFIG_PRINTING)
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
#if BACKEND_VM
    if (!atomic_load(&shared->booted)) {
        microkit_notify(0);
        uint64_t deadline = bench_now() + frequency / 100;
        while (bench_now() < deadline) {}
    }
#endif
    puts_raw("DELIVERY|FAIL: ");
    puts_raw(reason);
    puts_raw(" error=");
    number(atomic_load(&shared->error));
    puts_raw("\n");
    for (unsigned i = 0; i < atomic_load(&shared->log_length) && i < sizeof(shared->log); i++) {
        putc_raw(shared->log[i]);
    }
    puts_raw("\nBENCH_DIAGNOSTIC_END\n");
    for (;;) {
#if defined(__x86_64__)
        __asm__ volatile("pause");
#else
        __asm__ volatile("wfe");
#endif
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

#if FREQUENCY_PROBE
static void frequency_sample(uint64_t operation)
{
    frequency_probe->operation = operation;
    atomic_store_explicit(&frequency_probe->request, ++frequency_request, memory_order_release);
#if BENCH_LINUX_HOST
    frequency_host_capture();
#else
    microkit_notify(1);
#endif
    wait_counter(&frequency_probe->acknowledged, frequency_request);
    if (frequency_probe->error) {
        fail("frequency sampling failed");
    }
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
    puts_raw("FMETA,unikraft");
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
    if (workload != 0) {
        return;
    }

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

#ifndef BENCH_FULL_STATS
#define BENCH_FULL_STATS 0
#endif

#if BENCH_FULL_STATS
/* Complete-journal quantiles are computed only after the timed case finishes. */
static uint64_t ordered[MAX_EVENTS];

static void sift_down(unsigned root, unsigned count)
{
    for (;;) {
        unsigned child = root * 2 + 1;
        if (child >= count) {
            return;
        }

        if (child + 1 < count && ordered[child] < ordered[child + 1]) {
            child++;
        }

        if (ordered[root] >= ordered[child]) {
            return;
        }
        uint64_t temporary = ordered[root];
        ordered[root] = ordered[child];
        ordered[child] = temporary;
        root = child;
    }
}

static void sort_values(unsigned count)
{
    for (unsigned start = count / 2; start > 0; start--) {
        sift_down(start - 1, count);
    }

    for (unsigned end = count; end > 1; end--) {
        uint64_t temporary = ordered[0];
        ordered[0] = ordered[end - 1];
        ordered[end - 1] = temporary;
        sift_down(0, end - 1);
    }
}

static uint64_t event_metric(event_record *event, unsigned metric)
{
    switch (metric) {
    case 0:
        return event->published - event->scheduled;
    case 1:
        return event->entered - event->published;
    case 2:
        return event->exited - event->entered;
    case 3:
        return event->resumed - event->exited;
    case 4:
        return event->bottom_start - event->published;
    default:
        return event->bottom_end - event->published;
    }
}

static void dump_full_stats(unsigned repeat, unsigned count)
{
    if (count == 0) {
        return;
    }

    for (unsigned metric = 0; metric < 6; metric++) {
        for (unsigned i = 0; i < count; i++) {
            ordered[i] = event_metric(&shared->events[i], metric);
        }
        sort_values(count);
        unsigned p50 = (count - 1) * 50;
        unsigned p99 = (count - 1) * 99;
        puts_raw("Q");
        field(repeat);
        field(command);
        field(metric);
        field(count);
        field(ordered[p50 / 100]);
        field(ordered[(p50 + 99) / 100]);
        field(ordered[p99 / 100]);
        field(ordered[(p99 + 99) / 100]);
        field(ordered[count - 1]);
        putc_raw('\n');
    }
}
#endif

static void run_case(unsigned repeat, unsigned mode, unsigned rate, unsigned work, bool output)
{
    uint64_t start, end, progress_start, progress_end, count, drained;
    uint64_t period = rate ? frequency / rate : 0;
    uint64_t duration = frequency * BENCH_DURATION_MS / 1000;
    unsigned stride = mode == MODE_RATE ? 16 : 1;

    atomic_store(&shared->published, 0);
    atomic_store(&shared->stop, 0);
    shared->mode = mode;
    shared->workload = workload;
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

    wait_counter(&shared->bottom_done, count);
    validate_computation();
    if (!output) {
        return;
    }

#if BENCH_FULL_STATS
    dump_full_stats(repeat, count);
#endif
#if FREQUENCY_PROBE
    if (mode == MODE_BASELINE) {
        frequency_dump(repeat);
    }
#endif
    puts_raw("W");
    field(repeat);
    field(command);
    field(workload);
    field(atomic_load(&shared->bottom_done));
    putc_raw('\n');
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
        event_record *event = &shared->events[sequence - 1];
        puts_raw("B");
        field(repeat);
        field(command);
        field(sequence);
        field(event->bottom_start - event->published);
        field(event->bottom_end - event->published);
        putc_raw('\n');
    }
}

#if defined(__x86_64__)
#if !BENCH_LINUX_HOST
uintptr_t source_tsc_info;
#endif
static void calibrate_clock(void)
{
    static unsigned calibration;
    static uint64_t last_span;
    static uint64_t next_request;
    uint64_t best_span = UINT64_MAX;
    int64_t offset = 0;
    int64_t previous = atomic_load(&shared->clock_offset);
    for (unsigned round = 0; round < 256; round++) {
        uint64_t request = ++next_request;
        uint64_t before = bench_raw_now();
        atomic_store_explicit(&shared->clock_request, request, memory_order_release);
        wait_counter(&shared->clock_ack, request);
        uint64_t after = bench_raw_now();
        uint64_t tick = atomic_load(&shared->clock_tick);
        if (after - before < best_span) {
            best_span = after - before;
            offset = (int64_t)tick - (int64_t)(before + (after - before) / 2);
        }
    }
    atomic_store_explicit(&shared->clock_offset, offset, memory_order_release);
    puts_raw("XCLOCK");
    field(++calibration);
    field((uint64_t)offset);
    field(best_span);
    field((uint64_t)(offset - previous));
    putc_raw('\n');
    if (calibration > 1) {
        uint64_t drift = offset >= previous ? offset - previous : previous - offset;
        if (drift > (last_span + best_span) / 2 + frequency / 1000000) {
            fail("receiver clock offset drift exceeds calibration uncertainty plus 1us");
        }
    }
    last_span = best_span;
}
#endif

void init(void)
{
#if defined(__x86_64__) && !BENCH_LINUX_HOST
    extern uintptr_t source_tsc_info;
    uint32_t *mhz = (uint32_t *)(source_tsc_info + sizeof(seL4_BootInfoHeader));
    atomic_store(&shared->clock_hz, (uint64_t)*mhz * 1000000);
#ifndef CONFIG_PRINTING
    microkit_x86_ioport_write_8(0, 0x3f9, 0);
    microkit_x86_ioport_write_8(0, 0x3fb, 0x80);
    microkit_x86_ioport_write_8(0, 0x3f8, 1);
    microkit_x86_ioport_write_8(0, 0x3f9, 0);
    microkit_x86_ioport_write_8(0, 0x3fb, 3);
    microkit_x86_ioport_write_8(0, 0x3fa, 7);
    microkit_x86_ioport_write_8(0, 0x3fc, 3);
#endif
#endif
#if FREQUENCY_PROBE
    atomic_store_explicit(&frequency_probe->serial_ready, 1, memory_order_release);
#endif
    frequency = bench_frequency();
    wait_counter(&shared->mask_test, 10);
    publish(1, bench_now());
    wait_counter(&shared->mask_test, 20);
    wait_until(bench_now() + frequency / 1000);
    publish(2, bench_now());
    wait_counter(&shared->booted, 1);
#if FREQUENCY_PROBE && BENCH_LINUX_HOST
    frequency_host_setup();
#endif
    if (atomic_load(&shared->mask_test) != 1) {
        fail("nested IRQ masking test incomplete");
    }
#if defined(__x86_64__)
    calibrate_clock();
#endif
    puts_raw("UKTEST|PASS: nested IRQ masking, no-yield preemption and idle wakeup\n");
    puts_raw("META,");
#if BACKEND_LINUXU
    puts_raw("linuxu,");
#elif BENCH_LINUX_HOST
    puts_raw("kvm,");
#elif BACKEND_LIBVMM
    puts_raw("libvmm,");
#elif BACKEND_LR
    puts_raw("lr,");
#elif BACKEND_VM
    puts_raw("vm,");
#else
    puts_raw("pd,");
#endif
#if defined(__x86_64__)
    puts_raw("vb105-x86,");
#elif defined(BOARD_maaxboard)
    puts_raw("maaxboard,");
#else
    puts_raw("qemu_virt_aarch64,");
#endif
#if BACKEND_LINUXU
    puts_raw("linux-signal,");
#elif BENCH_LINUX_HOST
    puts_raw("linux-kvm,");
#elif defined(CONFIG_DEBUG_BUILD)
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
#if BACKEND_LIBVMM
    puts_raw("PATH,Unikraft,libvmm,software-LAPIC,x2APIC-MSR-compat,IOAPIC-pin0,vector64\n");
#endif
    static const unsigned rates[] = { 1000, 10000, 50000 };
    static const unsigned work[] = { 0, 64 };
    for (workload = 0; workload < 3; workload++) {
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
    }

#if defined(__x86_64__)
    calibrate_clock();
#endif
#if FREQUENCY_PROBE
    frequency_sample(2);
#endif
    puts_raw("DELIVERY|PASS: all sequences, payloads and resumptions verified\n");
}

void notified(microkit_channel ch)
{
    fail("unexpected source notification");
}
