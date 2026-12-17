/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include <stdatomic.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <uk/config.h>
#include <uk/console/driver.h>
#include <uk/boot/earlytab.h>
#include <uk/plat/common/boot_time.h>
#include <uk/plat/common/boot_profile.h>
#if CONFIG_PLAT_CARRELS
#include <microkit.h>
#elif CONFIG_PLAT_LINUXU
#include <linuxu/syscall.h>
#endif
#include "../boot.h"

static char log_buffer[8192];
static unsigned log_length;
static struct uk_console console;

#if CONFIG_KVM_BOOT_PROFILE
static struct boot_profile boot_profile;

void uk_kvm_boot_profile_mark(unsigned phase)
{
    if (boot_profile.count >= BOOT_PROFILE_MARKS) {
        __builtin_trap();
    }

    struct boot_profile_mark *mark = &boot_profile.marks[boot_profile.count++];
    mark->ticks = ukplat_boot_time_now();
    mark->phase = phase;
}
#endif

static __ssz log_out(struct uk_console *device __unused, const char *str, __sz len)
{
    for (unsigned i = 0; i < len && log_length < sizeof(log_buffer); i++) {
        log_buffer[log_length++] = str[i];
    }
    return len;
}
static const struct uk_console_ops console_ops = { .out = log_out };
static int console_init(struct ukplat_bootinfo *info __unused)
{
    uk_console_init(&console, "boot-log", &console_ops, UK_CONSOLE_FLAG_STDOUT, UK_CONSOLE_CLASS_UART);
    uk_console_register(&console);
    return 0;
}
UK_BOOT_EARLYTAB_ENTRY(console_init, 0);

#if CONFIG_PLAT_CARRELS
int uk_app_main(void)
#else
int main(void)
#endif
{
    uint64_t end = ukplat_boot_time_now();
    uk_boot_profile_mark(UK_BOOT_PHASE_MAIN);
    struct boot_record result = { BOOT_MAGIC, ukplat_boot_started_at, end, 0 };
    /* Functional validation is outside the measured interval. */
    unsigned char *memory = malloc(256);
    int fd = open("/boot-check", O_CREAT | O_RDWR, 0600);
    if (memory && fd >= 0) {
        for (unsigned i = 0; i < 256; i++) {
            memory[i] = (unsigned char)i;
        }
        if (pwrite(fd, memory, 256, 0) == 256) {
            unsigned char check[256];
            if (pread(fd, check, 256, 0) == 256) {
                result.passed = 1;
                for (unsigned i = 0; i < 256; i++) {
                    if (check[i] != (unsigned char)i) {
                        result.passed = 0;
                    }
                }
            }
        }
        close(fd);
    }
    free(memory);
#if CONFIG_PLAT_LINUXU
    linuxu_check(linuxu_syscall(1, 3, (long)&result, sizeof(result), 0, 0, 0));
    linuxu_profile_dump();
#if CONFIG_LINUXU_BOOT_PREFAULT && !CONFIG_LINUXU_BOOT_PROFILE
    uint64_t preparation[2] = { 0x554b505245504152ULL, linuxu_prepared_ticks };
    linuxu_check(linuxu_syscall(1, 3, (long)preparation, sizeof(preparation), 0, 0, 0));
#endif
    linuxu_syscall(231, result.passed ? 0 : 1, 0, 0, 0, 0, 0);
#elif CONFIG_PLAT_CARRELS
    volatile struct boot_record *record = (void *)BOOT_SHARED;
    record->start = result.start;
    record->end = result.end;
    record->passed = result.passed;
    __atomic_store_n(&record->magic, result.magic, __ATOMIC_RELEASE);
    seL4_Word badge;
    (void)seL4_Recv(1, &badge, 4);
#else
#if CONFIG_KVM_BOOT_PROFILE
    boot_profile.magic = BOOT_PROFILE_MAGIC;
    volatile struct boot_profile *profile = (void *)(BOOT_SHARED + 256);
    *profile = boot_profile;
#endif
    volatile struct boot_record *record = (void *)BOOT_SHARED;
    record->start = result.start;
    record->end = result.end;
    record->passed = result.passed;
    __atomic_store_n(&record->magic, result.magic, __ATOMIC_RELEASE);
#if BOOT_QEMU
    const char *message = result.passed ? "BOOTQEMU|PASS\n" : "BOOTQEMU|FAIL\n";
    while (*message) {
        __asm__ volatile("outb %0, $0xe9" ::"a"(*message++));
    }
#endif
    __asm__ volatile("outb %0, $0xf4" ::"a"((unsigned char)0x42) : "memory");
#endif
    for (;;) {}
}
