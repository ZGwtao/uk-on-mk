# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif
export MICROKIT_SDK := $(abspath $(MICROKIT_SDK))
export MICROKIT_CONFIG ?= smp-debug
export EXAMPLE := $(abspath .)
export ROOT := $(abspath ../..)
export COMMON := $(ROOT)/linux-bench-common
export MICROKIT_TOOL ?= $(ROOT)/dep/microkit/target/debug/microkit
export FREQUENCY_PROBE ?= 0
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
export BUILD_DIR ?= $(EXAMPLE)/build/$(MICROKIT_CONFIG)/cpu$(RECEIVER_CPU)-$(SOURCE_CPU)$(if $(filter 1,$(FREQUENCY_PROBE)),-frequency,)
all clean: $(BUILD_DIR)/Makefile FORCE
	$(MAKE) -C $(BUILD_DIR) $@
$(BUILD_DIR)/Makefile: delivery.mk
	mkdir -p $(BUILD_DIR)
	cp $< $@
.PHONY: all clean FORCE
FORCE:
