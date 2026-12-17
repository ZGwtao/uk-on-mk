/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <uk/config.h>
#include <uk/lcpu.h>
#include <uk/sched.h>
#include <uk/semaphore.h>
#include <uk/console/driver.h>
#include <uk/boot/earlytab.h>
#include <uk/init.h>
#if CONFIG_PLAT_CARRELS
#include <carrels/events.h>
#elif CONFIG_PLAT_LINUXU
#include <linuxu/syscall.h>
#else
#include <uk/intctlr.h>
#endif
#include "bench.h"

static bench_shared *shared = (bench_shared *)SHARED_ADDRESS;
#if !CONFIG_PLAT_CARRELS
static struct uk_semaphore bottom_sem;
#endif
static struct uk_semaphore idle_test_sem;
#if !CONFIG_PLAT_CARRELS
static _Atomic unsigned pending;
#endif
static uint64_t checksum;
static int ram_file;
static char file_buffer[256];

static __ssz console_out(struct uk_console *dev __unused, const char *str, __sz len)
{
    for (unsigned i = 0; i < len; i++) {
        uint64_t offset = atomic_load(&shared->log_length);
        if (offset >= sizeof(shared->log)) {
            break;
        }
#if UKDELIVERY_SELFTEST
        __asm__ volatile("outb %0, $0xe9" ::"a"(str[i]));
#endif
        shared->log[offset] = str[i];
        atomic_store(&shared->log_length, offset + 1);
    }
    return len;
}

static const struct uk_console_ops console_ops = { .out = console_out };
static struct uk_console console;

static int console_init(struct ukplat_bootinfo *ctx __unused)
{
#if UKDELIVERY_SELFTEST
    /* QEMU has2GiB so the journal GPA is backed, but reserve everything above
     *128MiB before the allocator can treat the journal as ordinary heap. */
    for (unsigned i = 0; i < ctx->mrds.count; i++) {
        struct ukplat_memregion_desc *mrd = &ctx->mrds.mrds[i];
        if (mrd->type != UKPLAT_MEMRT_FREE) {
            continue;
        }
        if (mrd->pbase >= 0x8000000) {
            mrd->type = UKPLAT_MEMRT_RESERVED;
        } else if (mrd->pbase + mrd->len > 0x8000000) {
            mrd->len = 0x8000000 - mrd->pbase;
            mrd->pg_count = mrd->len / 4096;
        }
    }
#endif
#if CONFIG_PLAT_LINUXU
    linuxu_check(linuxu_syscall(9, SHARED_ADDRESS, 0x200000, 3, 0x100001, 3, 0));
#endif
    uk_console_init(&console, "bench-log", &console_ops, UK_CONSOLE_FLAG_STDOUT, UK_CONSOLE_CLASS_UART);
    uk_console_register(&console);
    return 0;
}
UK_BOOT_EARLYTAB_ENTRY(console_init, 0);

static void fail(unsigned reason)
{
    atomic_store(&shared->error, reason);
#if UKDELIVERY_SELFTEST
    const char *message = "UKX86|FAIL\n";
    while (*message) {
        __asm__ volatile("outb %0, $0xe9" ::"a"(*message++));
    }
#endif
    for (;;) {}
}

static __attribute__((noinline)) void top_half(void)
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

#if CONFIG_PLAT_CARRELS
static void event_entry(microkit_channel channel __unused, void *arg __unused)
{
    top_half();
}
#else
static int event_entry(void *arg __unused)
{
    top_half();
    atomic_store_explicit(&pending, 1, memory_order_release);
    return 1;
}
#endif

#if !CONFIG_PLAT_CARRELS
static bool poll_events(void)
{
    if (!atomic_exchange_explicit(&pending, 0, memory_order_acquire)) {
        return false;
    }
    uk_semaphore_up(&bottom_sem);
    return true;
}

#endif

static __attribute__((noinline)) void bottom_process(void)
{
    uint64_t done = atomic_load(&shared->bottom_done);
    uint64_t handled = atomic_load_explicit(&shared->handled, memory_order_acquire);
    while (done < handled) {
        event_record *event = &shared->events[done];
        event->bottom_start = bench_now();
        volatile uint64_t *buffer = malloc(128);
        if (!buffer) {
            fail(101);
        }
        for (unsigned i = 0; i < 16; i++) {
            buffer[i] = event->result ^ i;
        }
        for (unsigned i = 0; i < 16; i++) {
            if (buffer[i] != (event->result ^ i)) {
                fail(102);
            }
        }
        free((void *)buffer);
        event->bottom_end = bench_now();
        atomic_store_explicit(&shared->bottom_done, ++done, memory_order_release);
        if (done == 2 && atomic_load(&shared->mask_test) == 20) {
            uk_semaphore_up(&idle_test_sem);
        }
    }
}

#if CONFIG_PLAT_CARRELS
static void bottom_entry(microkit_channel channel __unused, void *arg __unused)
{
    bottom_process();
}
#else
static __noreturn void bottom_worker(void *arg __unused)
{
    for (;;) {
        uk_semaphore_down(&bottom_sem);
        bottom_process();
    }
}
#endif

static __attribute__((noinline)) void ordinary_unit(unsigned workload)
{
    if (workload == 0) {
        for (unsigned i = 0; i < WORK_BATCH; i++) {
            checksum = bench_mix(checksum);
        }
    } else if (workload == 1) {
        volatile uint64_t *buffer = malloc(256);
        if (!buffer) {
            fail(103);
        }
        for (unsigned i = 0; i < 32; i++) {
            buffer[i] = checksum ^ i;
        }
        for (unsigned i = 0; i < 32; i++) {
            if (buffer[i] != (checksum ^ i)) {
                fail(104);
            }
        }
        checksum = bench_mix(checksum);
        free((void *)buffer);
    } else {
        memset(file_buffer, (unsigned char)checksum, sizeof(file_buffer));
        if (pwrite(ram_file, file_buffer, sizeof(file_buffer), 0) != sizeof(file_buffer)) {
            fail(105);
        }
        memset(file_buffer, 0, sizeof(file_buffer));
        if (pread(ram_file, file_buffer, sizeof(file_buffer), 0) != sizeof(file_buffer)) {
            fail(106);
        }
        for (unsigned i = 0; i < sizeof(file_buffer); i++) {
            if ((unsigned char)file_buffer[i] != (unsigned char)checksum) {
                fail(107);
            }
        }
        checksum = bench_mix(checksum);
    }
}

static void record_resumption(void)
{
    uint64_t handled = atomic_load_explicit(&shared->handled, memory_order_acquire);
    uint64_t resumed = atomic_load(&shared->resumed);
    uint64_t now = bench_now();
    while (resumed < handled) {
        shared->events[resumed++].resumed = now;
    }
    atomic_store_explicit(&shared->resumed, resumed, memory_order_release);
}

#if UKDELIVERY_SELFTEST
static void self_ipi(void)
{
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0x1b));
    if (low & (1U << 10)) {
        __asm__ volatile("wrmsr" ::"c"(0x83f), "a"(BENCH_VECTOR), "d"(0));
    } else {
        *(volatile uint32_t *)0xfee00300 = (1U << 18) | BENCH_VECTOR;
    }
}

static void run_selftest(void)
{
    ram_file = open("/bench", O_CREAT | O_RDWR, 0600);
    if (ram_file < 0) {
        fail(120);
    }
    for (unsigned workload = 0; workload < 3; workload++) {
        for (unsigned cost = 0; cost <= 64; cost += 64) {
            atomic_store(&shared->published, 0);
            atomic_store(&shared->handled, 0);
            atomic_store(&shared->bottom_done, 0);
            shared->handler_work = cost;
            checksum = 1;
            for (unsigned seq = 1; seq <= 256; seq++) {
                unsigned long outer = uk_lcpu_save_irqf();
                unsigned long inner = uk_lcpu_save_irqf();
                event_record *event = &shared->events[seq - 1];
                event->payload = bench_payload(seq);
                event->published = bench_now();
                atomic_store(&shared->published, seq);
                self_ipi();
                ordinary_unit(workload);
                uk_lcpu_restore_irqf(inner);
                if (!uk_lcpu_irqs_disabled() || atomic_load(&shared->handled) != seq - 1) {
                    fail(121);
                }
                uint64_t live = seq;
                volatile unsigned steps = 0;
                uk_lcpu_restore_irqf(outer);
                do {
                    live = bench_mix(live);
                    steps++;
                    __asm__ volatile("" : "+r"(live));
                    if (steps > 1000000) {
                        fail(122);
                    }
                } while (atomic_load(&shared->handled) != seq);
                uint64_t expected = seq;
                for (unsigned i = 0; i < steps; i++) {
                    expected = bench_mix(expected);
                }
                if (live != expected) {
                    fail(123);
                }
                expected = event->payload;
                for (unsigned i = 0; i < cost; i++) {
                    expected = bench_mix(expected);
                }
                if (event->result != expected) {
                    fail(124);
                }
                while (atomic_load(&shared->bottom_done) != seq) {
                    uk_sched_yield();
                }
            }
        }
    }
    const char *message = "UKX86|PASS: 1536 IRQs; nested masking; live computation; allocator and RAMFS\n";
    while (*message) {
        __asm__ volatile("outb %0, $0xe9" ::"a"(*message++));
    }
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
#endif

#if FREQUENCY_PROBE && CONFIG_PLAT_CARRELS
void frequency_receiver_init(void);
void frequency_receiver_capture(void);
static void frequency_top(microkit_channel channel, void *arg)
{
    frequency_receiver_capture();
}
#endif

#if CONFIG_PLAT_CARRELS
int uk_app_main(int argc __unused, char **argv __unused)
#else
int main(int argc __unused, char **argv __unused)
#endif
{
#if CONFIG_PLAT_CARRELS
    if (carrels_event_register(0, bottom_entry, NULL) < 0) {
        fail(108);
    }
#else
    uk_semaphore_init(&bottom_sem, 0);
    if (!uk_sched_thread_create(uk_sched_current(), bottom_worker, NULL, "event-bottom")) {
        fail(108);
    }
    if (uk_sched_platform_poll_register(poll_events) < 0) {
        fail(109);
    }
#endif
#if CONFIG_PLAT_CARRELS
#if FREQUENCY_PROBE
    frequency_receiver_init();
    if (carrels_event_register_top(1, frequency_top, NULL) < 0) {
        fail(118);
    }
#endif
    if (carrels_event_register_top(0, event_entry, NULL) < 0) {
        fail(110);
    }
#else
#if CONFIG_PLAT_LINUXU
    if (linuxu_event_register(event_entry, NULL) < 0) {
#else
    if (uk_intctlr_irq_register(BENCH_IRQ, event_entry, NULL) < 0) {
#endif
        fail(111);
    }
#endif
#if UKDELIVERY_SELFTEST
    run_selftest();
#endif
    uk_semaphore_init(&idle_test_sem, 0);
#if CONFIG_PLAT_CARRELS
    for (unsigned i = 0; i < 8; i++) {
        seL4_SetMR(i, 0x12340000UL + i);
    }
#endif
    unsigned long outer = uk_lcpu_save_irqf();
    unsigned long inner = uk_lcpu_save_irqf();
    atomic_store_explicit(&shared->mask_test, 10, memory_order_release);
    while (atomic_load_explicit(&shared->published, memory_order_acquire) != 1) {}
#if CONFIG_PLAT_CARRELS
    while ((microkit_irq_pending() & 1) == 0) {}
#else
    while (atomic_load_explicit(&shared->events[0].relay, memory_order_acquire) == 0) {}
#endif
    if (atomic_load(&shared->handled) != 0) {
        fail(115);
    }
    uk_lcpu_restore_irqf(inner);
    if (!uk_lcpu_irqs_disabled() || atomic_load(&shared->handled) != 0) {
        fail(112);
    }
    uk_lcpu_restore_irqf(outer);
    if (uk_lcpu_irqs_disabled()) {
        fail(113);
    }
    /* No cooperative yield: the top half must preempt this computation. */
    while (atomic_load_explicit(&shared->handled, memory_order_acquire) != 1) {}
#if CONFIG_PLAT_CARRELS
    for (unsigned i = 0; i < 8; i++) {
        if (seL4_GetMR(i) != 0x12340000UL + i) {
            fail(117);
        }
    }
#endif
    atomic_store_explicit(&shared->mask_test, 20, memory_order_release);
    uk_semaphore_down(&idle_test_sem);
    if (atomic_load(&shared->bottom_done) != 2) {
        fail(116);
    }
    atomic_store(&shared->published, 0);
    atomic_store(&shared->handled, 0);
    atomic_store(&shared->bottom_done, 0);
    atomic_store(&shared->mask_test, 1);
    ram_file = open("/bench", O_CREAT | O_RDWR, 0600);
    if (ram_file < 0) {
        fail(114);
    }
    atomic_store_explicit(&shared->booted, 1, memory_order_release);
    uint64_t previous = 0;
    for (;;) {
        uint64_t command = atomic_load_explicit(&shared->command, memory_order_acquire);
        if (command == previous) {
            bench_clock_respond(shared);
            continue;
        }
        checksum = 1;
        atomic_store(&shared->handled, 0);
        atomic_store(&shared->resumed, 0);
        atomic_store(&shared->bottom_done, 0);
        atomic_store(&shared->progress, 0);
        atomic_store(&shared->callbacks, 0);
        atomic_store_explicit(&shared->ready, command, memory_order_release);
        unsigned batch = 0;
        while (!atomic_load_explicit(&shared->stop, memory_order_acquire)) {
            ordinary_unit(shared->workload);
            atomic_fetch_add(&shared->progress, 1);
            record_resumption();
            if (++batch == 16) {
                batch = 0;
                uk_sched_yield();
            }
        }
        while (atomic_load(&shared->bottom_done) != atomic_load(&shared->published)) {
            record_resumption();
            uk_sched_yield();
        }
        record_resumption();
        atomic_store(&shared->checksum, checksum);
        atomic_store_explicit(&shared->done, command, memory_order_release);
        previous = command;
    }
}
