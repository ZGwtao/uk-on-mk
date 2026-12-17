# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
CC ?= gcc
COMMON := ../linux-bench-common
CFLAGS := -O3 -g -std=gnu11 -Wall -Wextra -Werror -mgeneral-regs-only -mno-red-zone -I$(COMMON) -pthread
LDFLAGS ?= -static
.PHONY: all clean
all: signal-bench
work.o: $(COMMON)/work.c $(COMMON)/bench.h Makefile
	$(CC) $(CFLAGS) -ffreestanding -fno-stack-protector -fno-pie -fno-asynchronous-unwind-tables -c $< -o $@
signal-bench: signal.c $(COMMON)/host.c work.o $(COMMON)/host.h $(COMMON)/bench.h Makefile
	$(CC) $(CFLAGS) signal.c $(COMMON)/host.c work.o $(LDFLAGS) -o $@
clean:
	rm -f signal-bench work.o

signal-frequency: signal.c $(COMMON)/host.c work.o $(COMMON)/frequency-linux.c $(COMMON)/frequency.h $(COMMON)/host.h Makefile
	$(CC) $(CFLAGS) -DFREQUENCY_PROBE=1 signal.c $(COMMON)/host.c work.o $(COMMON)/frequency-linux.c $(LDFLAGS) -Wl,-z,noexecstack -o $@
