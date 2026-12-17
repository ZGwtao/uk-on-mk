# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
UK := $(PROJECT_ROOT)/dep/unikraft
UK_BUILD := $(CURDIR)/uk
UK_IMAGE := $(UK_BUILD)/ukdelivery_default-x86_64

$(UK_BUILD)/.config: $(EXAMPLE)/app/defconfig.common $(X86_EXAMPLE)/defconfig.linuxu Makefile
	mkdir -p $(UK_BUILD)
	sed '/CONFIG_ARCH_ARM_64=y/d' $(EXAMPLE)/app/defconfig.common > $(UK_BUILD)/defconfig
	cat $(X86_EXAMPLE)/defconfig.linuxu >> $(UK_BUILD)/defconfig
	env -u BUILD_DIR -u MAKEFLAGS -u MAKEOVERRIDES $(MAKE) -C $(UK) A=$(EXAMPLE)/app O=$(UK_BUILD) C=$@ UK_DEFCONFIG=$(UK_BUILD)/defconfig CROSS_COMPILE=x86_64-linux-gnu- defconfig
.PHONY: all uk-build
all: receiver.elf linuxu-uk-bench
uk-build: $(UK_BUILD)/.config
	env -u BUILD_DIR -u MAKEFLAGS -u MAKEOVERRIDES $(MAKE) -C $(UK) A=$(EXAMPLE)/app O=$(UK_BUILD) C=$(UK_BUILD)/.config CROSS_COMPILE=x86_64-linux-gnu- -j6
receiver.elf: uk-build
	x86_64-linux-gnu-objcopy --update-section .uk_bootinfo=$(UK_IMAGE).bootinfo $(UK_IMAGE).dbg $@
linuxu-uk-bench: $(X86_EXAMPLE)/linuxu_host.c $(EXAMPLE)/source.c $(EXAMPLE)/bench.h Makefile
	/usr/bin/gcc -O3 -g -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
	 -mgeneral-regs-only -mno-red-zone -pthread -static -DBENCH_SOURCE=1 -DBENCH_LINUX_HOST=1 \
	 -DBACKEND_LINUXU=1 -DBENCH_DURATION_MS=$(BENCH_DURATION_MS) -DBENCH_SAMPLES=$(BENCH_SAMPLES) \
	 -DBENCH_REPEATS=$(BENCH_REPEATS) -DBENCH_FULL_STATS=1 -DFREQUENCY_PROBE=0 -I$(EXAMPLE) \
	 $(X86_EXAMPLE)/linuxu_host.c $(EXAMPLE)/source.c -o $@
