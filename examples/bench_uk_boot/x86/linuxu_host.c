/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#define _GNU_SOURCE
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include "../boot.h"
static void fail(const char *message)
{
    perror(message);
    exit(1);
}
static uint64_t now_ns(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &time)) {
        fail("clock");
    }
    return (uint64_t)time.tv_sec * 1000000000 + time.tv_nsec;
}
static uint64_t tsc(void)
{
    unsigned low, high;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(low), "=d"(high)::"memory");
    return ((uint64_t)high << 32) | low;
}
int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "Usage: %s receiver.elf CPU COUNT\n", argv[0]);
        return 2;
    }
    cpu_set_t cpus;
    unsigned cpu = strtoul(argv[2], NULL, 0), count = strtoul(argv[3], NULL, 0);
    if (cpu >= CPU_SETSIZE || count == 0) {
        return 2;
    }
    CPU_ZERO(&cpus);
    CPU_SET(cpu, &cpus);
    if (sched_setaffinity(0, sizeof(cpus), &cpus)) {
        fail("affinity");
    }
    uint64_t start = now_ns(), ticks = tsc();
    while (now_ns() - start < 100000000) {}
    uint64_t elapsed = now_ns() - start;
    uint64_t hz = (uint64_t)((__uint128_t)(tsc() - ticks) * 1000000000 / elapsed);
    printf("BOOTMETA,linuxu,%llu,%u\n", (unsigned long long)hz, count);
    for (unsigned i = 0; i < count; i++) {
        int descriptors[2];
        if (pipe(descriptors)) {
            fail("pipe");
        }
        start = now_ns();
        pid_t child = fork();
        if (child < 0) {
            fail("fork");
        }
        if (child == 0) {
            close(descriptors[0]);
            if (dup2(descriptors[1], 3) < 0) {
                _exit(111);
            }
            if (descriptors[1] != 3) {
                close(descriptors[1]);
            }
            execl(argv[1], argv[1], NULL);
            _exit(112);
        }
        close(descriptors[1]);
        struct boot_record record;
        size_t received = 0;
        while (received < sizeof(record)) {
            ssize_t bytes = read(descriptors[0], (char *)&record + received, sizeof(record) - received);
            if (bytes <= 0) {
                fail("receiver report");
            }
            received += bytes;
        }
        uint64_t external = now_ns() - start;
        close(descriptors[0]);
        int status;
        if (waitpid(child, &status, 0) != child) {
            fail("waitpid");
        }
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            fail("receiver status");
        }
        if (!boot_record_valid(&record)) {
            fail("boot record");
        }
        printf("BOOT,linuxu,%u,%llu,%llu,%llu,%llu,%llu\n", i + 1, (unsigned long long)(record.end - record.start),
               (unsigned long long)hz, (unsigned long long)record.start, (unsigned long long)record.end,
               (unsigned long long)external);
    }
    puts("BOOT|PASS: fresh images reached main and allocator/RAMFS checks passed");
    return 0;
}
