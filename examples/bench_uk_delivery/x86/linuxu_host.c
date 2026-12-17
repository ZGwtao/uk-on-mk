/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#define _GNU_SOURCE
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include "host.h"
#include "../bench.h"

static pid_t receiver;
static bench_shared *state = (void *)SHARED_ADDRESS;

static void fail(const char *reason)
{
    perror(reason);
    if (receiver > 0) {
        kill(receiver, SIGKILL);
        waitpid(receiver, NULL, 0);
    }
    exit(1);
}

static void cleanup(void)
{
    if (receiver > 0) {
        kill(receiver, SIGKILL);
        waitpid(receiver, NULL, 0);
    }
}

static void pin(unsigned cpu)
{
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(cpu, &cpus);
    if (sched_setaffinity(0, sizeof(cpus), &cpus)) {
        fail("sched_setaffinity");
    }
}

static uint64_t monotonic(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &time)) {
        fail("clock_gettime");
    }
    return (uint64_t)time.tv_sec * 1000000000 + time.tv_nsec;
}

void microkit_notify(unsigned channel)
{
    static uint64_t previous, relayed;
    uint64_t command = atomic_load(&state->command);
    if (command != previous) {
        previous = command;
        relayed = 0;
    }
    uint64_t available = atomic_load_explicit(&state->published, memory_order_acquire);
    uint64_t now = bench_raw_now();
    while (relayed < available) {
        atomic_store_explicit(&state->events[relayed++].relay, now, memory_order_release);
    }
    if (kill(receiver, SIGUSR1)) {
        fail("kill SIGUSR1");
    }
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "Usage: %s receiver.elf RECEIVER_CPU SOURCE_CPU\n", argv[0]);
        return 2;
    }
    unsigned receiver_cpu = strtoul(argv[2], NULL, 0);
    unsigned source_cpu = strtoul(argv[3], NULL, 0);
    if (receiver_cpu >= CPU_SETSIZE || source_cpu >= CPU_SETSIZE) {
        return 2;
    }
    setvbuf(stdout, NULL, _IONBF, 0);
    pin(source_cpu);
    int journal = memfd_create("unikraft-delivery", 0);
    if (journal < 0 || ftruncate(journal, 0x200000)) {
        fail("memfd journal");
    }
    void *mapping = mmap((void *)SHARED_ADDRESS, 0x200000, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED_NOREPLACE,
                         journal, 0);
    if (mapping == MAP_FAILED) {
        fail("journal mmap");
    }
    uint64_t start = monotonic(), ticks = bench_raw_now();
    while (monotonic() - start < 100000000) {}
    uint64_t elapsed = monotonic() - start;
    atomic_store(&state->clock_hz, (bench_raw_now() - ticks) * 1000000000 / elapsed);
    receiver = fork();
    if (receiver < 0) {
        fail("fork");
    }
    if (!receiver) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        pin(receiver_cpu);
        if (dup2(journal, 3) < 0) {
            fail("journal fd3");
        }
        execl(argv[1], argv[1], NULL);
        fail("exec receiver");
    }
    atexit(cleanup);
    printf("PATH,Unikraft,Linux-process,SIGUSR1,sigaltstack,rt_sigreturn\n");
    printf("HOSTCPUS,%u,%u\n", receiver_cpu, source_cpu);
    init();
    atomic_store(&state->host_finished, 1);
    cleanup();
    receiver = 0;
    return 0;
}
