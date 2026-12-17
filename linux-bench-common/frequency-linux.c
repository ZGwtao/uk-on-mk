/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "host.h"
#include "frequency.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/perf_event.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static frequency_state state;
static int msr_fd = -1, cycles_fd = -1, reference_fd = -1;
static uint64_t request_number;

static uint64_t read_msr(unsigned address)
{
    uint64_t value = 0;
    if (pread(msr_fd, &value, sizeof(value), address) != sizeof(value)) {
        state.error = errno ? errno : 1001;
    }

    return value;
}

static void capture(int signal)
{
    (void)signal;
    uint64_t request = atomic_load_explicit(&state.request, memory_order_acquire);
    frequency_snapshot *snapshot = &state.snapshot[(request - 1) & 1];
    if (state.supported) {
        struct {
            uint64_t count, enabled, running, cycles, reference;
        } values;
        snapshot->before = bench_now();
        snapshot->aperf = read_msr(MSR_APERF);
        snapshot->mperf = read_msr(MSR_MPERF);
        ssize_t size = read(cycles_fd, &values, sizeof(values));
        if (size != sizeof(values) || values.count != 2) {
            state.error = errno ? errno : 1002;
        } else {
            snapshot->cycles = values.cycles;
            snapshot->reference = values.reference;
            snapshot->enabled = values.enabled;
            snapshot->running = values.running;
        }

        snapshot->after = bench_now();
        snapshot->progress = atomic_load_explicit(&shared->progress, memory_order_relaxed);
    }

    atomic_store_explicit(&state.acknowledged, request, memory_order_release);
}

void frequency_source_setup(void)
{
    frequency_capabilities(&state);
    if (state.supported) {
        char name[64];
        snprintf(name, sizeof(name), "/dev/cpu/%u/msr", receiver_cpu);
        msr_fd = open(name, O_RDONLY | O_CLOEXEC);
        if (msr_fd < 0) {
            fail("open receiver MSR device; run as root with msr module loaded");
        }

        state.perf_control = read_msr(0x199);
        state.perf_status = read_msr(0x198);
        state.misc_enable = read_msr(0x1a0);
        if (state.hwp_supported) {
            state.hwp_enabled = read_msr(0x770);
            if (state.hwp_enabled & 1) {
                state.hwp_request = read_msr(0x774);
            }
        }

        struct perf_event_attr attr = { 0 };
        attr.type = PERF_TYPE_HARDWARE;
        attr.size = sizeof(attr);
        attr.config = PERF_COUNT_HW_CPU_CYCLES;
        attr.disabled = 1;
        attr.pinned = 1;
        attr.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        /* System-wide on the pinned receiver CPU, including kernel and guest.
         * The perf subsystem allocates counters without overriding the NMI
         * watchdog or other kernel-owned PMU state. */
        cycles_fd = syscall(SYS_perf_event_open, &attr, -1, receiver_cpu, -1, PERF_FLAG_FD_CLOEXEC);
        if (cycles_fd < 0) {
            fail("perf_event_open CPU cycles");
        }

        attr.config = PERF_COUNT_HW_REF_CPU_CYCLES;
        attr.disabled = 0;
        attr.pinned = 0;
        reference_fd = syscall(SYS_perf_event_open, &attr, -1, receiver_cpu, cycles_fd, PERF_FLAG_FD_CLOEXEC);
        if (reference_fd < 0) {
            fail("perf_event_open reference cycles");
        }

        if (ioctl(cycles_fd, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP)) {
            fail("enable perf counter group");
        }

        state.width = 64; /* perf returns extended, overflow-accounted counts. */
    }

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR2);
    if (pthread_sigmask(SIG_BLOCK, &mask, NULL)) {
        fail("block frequency sampling signal on source");
    }
}

void frequency_receiver_prepare(void)
{
    struct sigaction action = { .sa_handler = capture, .sa_flags = SA_RESTART | SA_ONSTACK };
    sigemptyset(&action.sa_mask);
    sigaddset(&action.sa_mask, SIGUSR1);
    if (sigaction(SIGUSR2, &action, NULL)) {
        fail("install frequency handler");
    }

    uint32_t a, b, c, d;
    frequency_cpuid(1, &a, &b, &c, &d);
    state.apic = b >> 24;
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR2);
    if (pthread_sigmask(SIG_UNBLOCK, &mask, NULL)) {
        fail("unblock receiver frequency signal");
    }
}

void frequency_source_sample(void)
{
    uint64_t request = ++request_number;
    atomic_store_explicit(&state.request, request, memory_order_release);
    int result = pthread_kill(receiver_thread, SIGUSR2);
    if (result) {
        errno = result;
        fail("frequency sampling signal");
    }

    uint64_t deadline = bench_now() + 5 * frequency;
    while (atomic_load_explicit(&state.acknowledged, memory_order_acquire) != request) {
        if (bench_now() > deadline) {
            fail("frequency sampler timed out");
        }
    }

    if (state.error) {
        errno = state.error;
        fail("frequency counter read failed");
    }
}

static void dump_snapshot(const frequency_snapshot *snapshot)
{
    printf(",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64,
           snapshot->before, snapshot->after, snapshot->aperf, snapshot->mperf, snapshot->cycles, snapshot->reference,
           snapshot->progress, snapshot->enabled, snapshot->running);
}

void frequency_source_dump(unsigned repeat, uint64_t command)
{
    printf("F,%u,%" PRIu64, repeat, command);
    dump_snapshot(&state.snapshot[0]);
    dump_snapshot(&state.snapshot[1]);
    putchar('\n');
}

void frequency_source_metadata(void)
{
    printf("FMETA,%s,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
           ",%" PRIu64 ",%" PRIu64 "\n",
           backend_name, state.supported, state.width, state.nominal_hz, state.apic, state.hwp_supported,
           state.hwp_enabled, state.hwp_request, state.perf_control, state.perf_status, state.misc_enable);
}
