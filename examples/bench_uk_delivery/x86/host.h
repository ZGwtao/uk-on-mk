/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once
#include <stdio.h>
typedef unsigned microkit_channel;
void microkit_notify(unsigned channel);
void init(void);
