# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
# Native Debian GCC matches the portable Linux binaries' workload compiler.
CC := /usr/bin/gcc
LD := /usr/bin/ld
BOARD_DIR := $(MICROKIT_SDK)/board/x86_64_generic/$(MICROKIT_CONFIG)
WORK_FLAGS := -O3 -g -std=gnu11 -Wall -Wextra -Werror -mgeneral-regs-only -mno-red-zone \
              -ffreestanding -fno-stack-protector -fno-pie -fno-asynchronous-unwind-tables \
              -I$(COMMON) -DSHARED_ADDRESS=0x60000000UL
CFLAGS := $(WORK_FLAGS) -nostdlib -I$(BOARD_DIR)/include -I$(EXAMPLE) \
          -DBENCH_DURATION_MS=$(BENCH_DURATION_MS) -DBENCH_SAMPLES=$(BENCH_SAMPLES) \
          -DBENCH_REPEATS=$(BENCH_REPEATS) -DFREQUENCY_PROBE=$(FREQUENCY_PROBE) -DRECEIVER_CPU=$(RECEIVER_CPU) -DSOURCE_CPU=$(SOURCE_CPU) -MD -MP
LDFLAGS := -L$(BOARD_DIR)/lib -Tmicrokit.ld
FLAGS := .flags-$(BENCH_DURATION_MS)-$(BENCH_SAMPLES)-$(BENCH_REPEATS)
$(FLAGS):
	rm -f .flags-*
	touch $@
source.o pd.o work.o: $(FLAGS)
all: loader.img loader-padded.img
%.o: $(EXAMPLE)/%.c $(EXAMPLE)/platform.h $(COMMON)/bench.h Makefile
	$(CC) $(CFLAGS) -c $< -o $@
work.o: $(COMMON)/work.c $(COMMON)/bench.h Makefile
	$(CC) $(WORK_FLAGS) -c $< -o $@
source.elf: source.o $(BOARD_DIR)/lib/libmicrokit.a
	$(LD) $(LDFLAGS) source.o -lmicrokit -o $@
ifeq ($(FREQUENCY_PROBE),1)
FREQUENCY_OBJECT := frequency.o
endif
receiver.elf: pd.o work.o $(FREQUENCY_OBJECT) $(BOARD_DIR)/lib/libmicrokit.a
	$(LD) $(LDFLAGS) pd.o work.o $(FREQUENCY_OBJECT) -lmicrokit -o $@
bench.system: $(EXAMPLE)/meta.py Makefile
	python $(EXAMPLE)/meta.py --receiver-cpu $(RECEIVER_CPU) --source-cpu $(SOURCE_CPU) $(if $(filter 1,$(FREQUENCY_PROBE)),--frequency,) --output $@
loader.img report.txt &: source.elf receiver.elf bench.system $(MICROKIT_TOOL) $(BOARD_DIR)/elf/monitor.elf
	$(MICROKIT_TOOL) bench.system --search-path . --board x86_64_generic \
	    --config $(MICROKIT_CONFIG) -o loader.img -r report.txt
loader-padded.img: loader.img $(ROOT)/scripts/pad_boot_module.py
	python $(ROOT)/scripts/pad_boot_module.py --input $< --output $@

clean:
	rm -f *.o *.d *.elf loader.img loader-padded.img report.txt bench.system
-include *.d
.PHONY: all clean
