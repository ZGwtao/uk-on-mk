# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
CC ?= gcc
LD ?= ld
OBJCOPY ?= objcopy
COMMON := ../linux-bench-common
CFLAGS := -O3 -g -std=gnu11 -Wall -Wextra -Werror -mgeneral-regs-only -mno-red-zone -I$(COMMON) -pthread
GUEST_FLAGS := $(CFLAGS) -ffreestanding -fno-stack-protector -fno-pie -fno-asynchronous-unwind-tables
LDFLAGS ?= -static
.PHONY: all clean check-guest
all: kvm-bench
work.o: $(COMMON)/work.c $(COMMON)/bench.h Makefile
	$(CC) $(GUEST_FLAGS) -c $< -o $@
guest.o: guest.c $(COMMON)/bench.h Makefile
	$(CC) $(GUEST_FLAGS) -c $< -o $@
entry.o: guest.S
	$(CC) $(GUEST_FLAGS) -c $< -o $@
guest.elf: entry.o guest.o work.o guest.ld
	$(LD) -T guest.ld entry.o guest.o work.o -o $@
guest.bin: guest.elf
	$(OBJCOPY) -O binary $< $@
blob.o: guest.bin
	$(LD) -r -b binary $< -o $@
kvm-bench: kvm.c $(COMMON)/host.c $(COMMON)/host.h blob.o Makefile
	$(CC) $(CFLAGS) kvm.c $(COMMON)/host.c blob.o $(LDFLAGS) -Wl,-z,noexecstack -o $@
clean:
	rm -f kvm-bench *.o guest.elf guest.bin qemu-test.elf qemu-test-32.elf qemu-test.log
qemu-boot.o: qemu-boot.S
	$(CC) $(GUEST_FLAGS) -c $< -o $@
guest-test.o: guest.c $(COMMON)/bench.h Makefile
	$(CC) $(GUEST_FLAGS) -DQEMU_SELFTEST -c $< -o $@
qemu-test.elf: qemu-boot.o entry.o guest-test.o work.o qemu-test.ld
	$(LD) -T qemu-test.ld qemu-boot.o entry.o guest-test.o work.o -o $@
qemu-test-32.elf: qemu-test.elf
	$(OBJCOPY) -O elf32-i386 $< $@
check-guest: qemu-test-32.elf
	python3 check_guest.py

kvm-frequency: kvm.c $(COMMON)/host.c blob.o $(COMMON)/frequency-linux.c $(COMMON)/frequency.h $(COMMON)/host.h Makefile
	$(CC) $(CFLAGS) -DFREQUENCY_PROBE=1 kvm.c $(COMMON)/host.c blob.o $(COMMON)/frequency-linux.c $(LDFLAGS) -Wl,-z,noexecstack -o $@
