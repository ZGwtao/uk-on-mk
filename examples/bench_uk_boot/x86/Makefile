# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
export PROJECT_ROOT := $(abspath ../../..)
export EXAMPLE := $(abspath ..)
export X86_EXAMPLE := $(abspath .)
export MICROKIT_SDK ?= $(PROJECT_ROOT)/dep/microkit/release/microkit-sdk-2.3.0-dev
export MICROKIT_CONFIG ?= smp-debug
export BACKEND ?= linuxu
export BOOT_QEMU ?= 0
export BOOT_PROFILE ?= 0
export KVM_BOOT_PROFILE ?= 0
export BOOT_PREFAULT ?= 0
export BOOT_NOHUGEPAGE ?= 0
export RECEIVER_CPU ?= 2
export SOURCE_CPU ?= 4
ifeq ($(MICROKIT_CONFIG),smp-benchmark)
export BOOT_COUNT ?= 100
else
export BOOT_COUNT ?= 5
endif
export BUILD_DIR ?= $(EXAMPLE)/build/x86_64_generic/$(MICROKIT_CONFIG)/$(BACKEND)
all: $(BUILD_DIR)/Makefile FORCE
	$(MAKE) -C $(BUILD_DIR) all
$(BUILD_DIR)/Makefile: boot.mk
	mkdir -p $(BUILD_DIR)
	cp $< $@
.PHONY: all FORCE
FORCE:
