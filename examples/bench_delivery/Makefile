# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif
export MICROKIT_SDK := $(abspath $(MICROKIT_SDK))
export MICROKIT_BOARD ?= qemu_virt_aarch64
export MICROKIT_CONFIG ?= smp-debug
export BACKEND ?= pd
export EXAMPLE := $(abspath .)
export ROOT := $(abspath ../..)
export LIBVMM := $(ROOT)/dep/libvmm
export SDDF := $(LIBVMM)/dep/sddf
export MICROKIT_TOOL ?= $(ROOT)/dep/microkit/target/debug/microkit
ifeq ($(MICROKIT_CONFIG),smp-benchmark)
export BENCH_DURATION_MS ?= 100
export BENCH_SAMPLES ?= 512
export BENCH_REPEATS ?= 3
else
export BENCH_DURATION_MS ?= 20
export BENCH_SAMPLES ?= 32
export BENCH_REPEATS ?= 1
endif
export BUILD_DIR ?= $(EXAMPLE)/build/$(MICROKIT_BOARD)/$(MICROKIT_CONFIG)/$(BACKEND)

all qemu clean: $(BUILD_DIR)/Makefile FORCE
	$(MAKE) -C $(BUILD_DIR) $@

$(BUILD_DIR)/Makefile: delivery.mk
	mkdir -p $(BUILD_DIR)
	cp $< $@

.PHONY: all qemu clean FORCE
FORCE:
