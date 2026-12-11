# SPDX-License-Identifier: BSD-2-Clause

ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif

ifeq ($(strip $(MICROKIT_BOARD)),)
$(error MICROKIT_BOARD must be specified)
endif

DEMKI_APP ?= udp-echo
DEMKI_MODE ?= server
BUILD_DIR ?= build/$(MICROKIT_BOARD)/$(DEMKI_APP)/$(DEMKI_MODE)

override BUILD_DIR := $(abspath ${BUILD_DIR})
override MICROKIT_SDK := $(abspath ${MICROKIT_SDK})

export ROOT := $(abspath ../..)
export EXAMPLE_DIR := $(abspath .)
export MICROKIT_CONFIG ?= debug
export DEMKI_APP
export DEMKI_MODE

IMAGE_FILE := $(BUILD_DIR)/demikernel.img

.PHONY: all qemu clean FORCE
all: $(IMAGE_FILE)

qemu $(IMAGE_FILE): $(BUILD_DIR)/Makefile FORCE
	$(MAKE) -C $(BUILD_DIR) $(notdir $@)

$(BUILD_DIR)/Makefile: unikernel.mk
	mkdir -p $(BUILD_DIR)
	cp $< $@

clean:
	rm -rf $(BUILD_DIR)

FORCE:
