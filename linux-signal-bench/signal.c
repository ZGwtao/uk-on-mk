/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "host.h"
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

const char *backend_name = "linux-signal";
static unsigned char alternate_stack[65536] __attribute__((aligned(64)));
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "signal handler requires lock-free atomics");

static void on_signal(int signal)
{
    (void)signal;
    bench_handler(shared);
}

void backend_setup(void)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    if (sigprocmask(SIG_BLOCK, &mask, NULL)) {
        fail("block SIGUSR1 on source thread");
    }
}

void backend_receiver(void)
{
    stack_t stack = { .ss_sp = alternate_stack, .ss_size = sizeof(alternate_stack) };
    struct sigaction action = { .sa_handler = on_signal, .sa_flags = SA_ONSTACK | SA_RESTART };
    sigemptyset(&action.sa_mask);
    if (sigaltstack(&stack, NULL) || sigaction(SIGUSR1, &action, NULL)) {
        fail("install signal handler");
    }

    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGUSR1);
    if (sigprocmask(SIG_UNBLOCK, &mask, NULL)) {
        fail("unblock SIGUSR1");
    }

    bench_receiver(shared);
}

void backend_deliver(void)
{
    int result = pthread_kill(receiver_thread, SIGUSR1);
    if (result) {
        errno = result;
        fail("pthread_kill SIGUSR1");
    }
}

void backend_describe(void)
{
    puts("PATH,SIGUSR1,pthread_kill-to-pinned-thread,SA_ONSTACK,automatic-same-signal-masking");
}
