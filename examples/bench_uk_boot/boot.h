/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#define BOOT_SHARED 0x60000000UL
#define BOOT_MAGIC 0x554b424f4f545041ULL
#define BOOT_PROFILE_MAGIC 0x554b4b564d505246ULL
#define BOOT_PROFILE_MARKS 32
struct boot_profile_mark {
    uint64_t phase;
    uint64_t ticks;
};
struct boot_profile {
    uint64_t magic;
    uint64_t count;
    struct boot_profile_mark marks[BOOT_PROFILE_MARKS];
};
struct boot_record {
    uint64_t magic;
    uint64_t start;
    uint64_t end;
    uint64_t passed;
};

static inline bool boot_record_valid(const volatile struct boot_record *record)
{
    return record->magic == BOOT_MAGIC && record->passed == 1 && record->end > record->start;
}
