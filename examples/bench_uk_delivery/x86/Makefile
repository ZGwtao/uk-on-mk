# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
ifneq ($(BACKEND),linuxu)
ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif
endif
export MICROKIT_SDK := $(abspath $(MICROKIT_SDK))
export PROJECT_ROOT := $(abspath ../../..)
export EXAMPLE := $(abspath ..)
export X86_EXAMPLE := $(abspath .)
export MICROKIT_CONFIG ?= smp-debug
export BACKEND ?= pd
export RECEIVER_CPU ?= 2
export SOURCE_CPU ?= 4
ifeq ($(MICROKIT_CONFIG),smp-benchmark)
export BENCH_DURATION_MS ?= 100
export BENCH_SAMPLES ?= 512
export BENCH_REPEATS ?= 3
else
export BENCH_DURATION_MS ?= 20
export BENCH_SAMPLES ?= 32
export BENCH_REPEATS ?= 1
endif
ifeq ($(BACKEND),linuxu)
export BUILD_DIR ?= $(EXAMPLE)/build/linuxu/$(MICROKIT_CONFIG)
BUILD_MAKE := linuxu.mk
else ifeq ($(BACKEND),libvmm)
export BUILD_DIR ?= $(EXAMPLE)/build/x86_64_generic_vtx/$(MICROKIT_CONFIG)/libvmm
BUILD_MAKE := libvmm.mk
else
export BUILD_DIR ?= $(EXAMPLE)/build/x86_64_generic/$(MICROKIT_CONFIG)/$(BACKEND)
BUILD_MAKE := x86.mk
endif
all guest.elf guest-32.elf: $(BUILD_DIR)/Makefile FORCE
	$(MAKE) -C $(BUILD_DIR) $@
$(BUILD_DIR)/Makefile: $(BUILD_MAKE)
	mkdir -p $(BUILD_DIR)
	cp $< $@
.PHONY: all FORCE
FORCE:
