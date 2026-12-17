/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once
#define _GNU_SOURCE
#include "bench.h"
#include <sys/types.h>
#include <pthread.h>

extern bench_shared *shared;
extern pthread_t receiver_thread;
extern unsigned receiver_cpu;
extern unsigned source_cpu;
extern uint64_t frequency;

void fail(const char *message);
void pin_cpu(unsigned cpu);
void backend_setup(void);
void backend_receiver(void);
void backend_deliver(void);
void backend_describe(void);
extern const char *backend_name;

#if FREQUENCY_PROBE
void frequency_source_setup(void);
void frequency_receiver_prepare(void);
void frequency_source_sample(void);
void frequency_source_dump(unsigned repeat, uint64_t command);
void frequency_source_metadata(void);
#endif
