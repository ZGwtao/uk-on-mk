# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
ARCH := x86_64
CC := clang
LD := ld.lld
AR := llvm-ar
RANLIB := llvm-ranlib
OBJCOPY := llvm-objcopy
UK := $(PROJECT_ROOT)/dep/unikraft
SDK_BOARD := $(MICROKIT_SDK)/board/x86_64_generic/$(MICROKIT_CONFIG)
BOARD_DIR := $(SDK_BOARD)
SDDF := $(PROJECT_ROOT)/dep/libvmm/dep/sddf
UK_BUILD := $(CURDIR)/uk
UK_IMAGE := $(UK_BUILD)/ukboot_$(if $(filter kvm,$(BACKEND)),qemu,default)-x86_64
CFLAGS := -target x86_64-none-elf -ffreestanding -nostdlib -mno-red-zone -mgeneral-regs-only \
 -O3 -g -std=gnu11 -Wall -Werror -Wno-unused-function -Wno-unused-parameter \
 -I$(EXAMPLE) -I$(SDK_BOARD)/include
SDDF_CUSTOM_LIBC := 1
CFLAGS += -I$(SDDF)/include -I$(SDDF)/include/microkit \
 -I$(SDDF)/include/sddf/util/custom_libc -include $(PROJECT_ROOT)/examples/bench_uk_delivery/sddf-compat.h \
 -DPRINTF_DISABLE_SUPPORT_FLOAT -DPRINTF_DISABLE_SUPPORT_EXPONENTIAL
include $(SDDF)/util/util.mk
SDDF_ASM_OBJS := $(addprefix util/custom_libc/,$(notdir $(patsubst %.S,%.o,$(wildcard $(SDDF)/util/custom_libc/x86_64/*.S))))
$(SDDF_ASM_OBJS): CFLAGS := $(filter-out -mgeneral-regs-only,$(CFLAGS))

$(UK_BUILD)/.config: $(EXAMPLE)/app/defconfig.common $(X86_EXAMPLE)/defconfig.$(BACKEND) Makefile
	mkdir -p $(UK_BUILD)
	sed '/CONFIG_ARCH_ARM_64=y/d' $(EXAMPLE)/app/defconfig.common > $(UK_BUILD)/defconfig
	cat $(X86_EXAMPLE)/defconfig.$(BACKEND) >> $(UK_BUILD)/defconfig
	$(if $(filter 1,$(KVM_BOOT_PROFILE)),echo CONFIG_KVM_BOOT_PROFILE=y >> $(UK_BUILD)/defconfig,true)
	$(if $(filter 1,$(BOOT_PROFILE)),echo CONFIG_LINUXU_BOOT_PROFILE=y >> $(UK_BUILD)/defconfig,true)
	$(if $(filter 1,$(BOOT_NOHUGEPAGE)),echo CONFIG_LINUXU_BOOT_NOHUGEPAGE=y >> $(UK_BUILD)/defconfig,true)
	$(if $(filter 1,$(BOOT_PREFAULT)),echo CONFIG_LINUXU_BOOT_PREFAULT=y >> $(UK_BUILD)/defconfig,true)
	env -u BUILD_DIR -u MAKEFLAGS -u MAKEOVERRIDES $(MAKE) -C $(UK) A=$(EXAMPLE)/app O=$(UK_BUILD) C=$@ UK_DEFCONFIG=$(UK_BUILD)/defconfig CROSS_COMPILE=x86_64-linux-gnu- defconfig
.PHONY: uk-build
uk-build: $(UK_BUILD)/.config libsddf_util_debug.a
	env -u BUILD_DIR -u MAKEFLAGS -u MAKEOVERRIDES $(MAKE) -C $(UK) A=$(EXAMPLE)/app O=$(UK_BUILD) C=$(UK_BUILD)/.config CROSS_COMPILE=x86_64-linux-gnu- SDDF=$(SDDF) BOARD_DIR=$(BOARD_DIR) SDDF_UTIL_LIB=$(CURDIR)/libsddf_util_debug.a -j6
receiver.elf: uk-build
	$(OBJCOPY) --update-section .uk_bootinfo=$(UK_IMAGE).bootinfo $(UK_IMAGE).dbg $@
ifeq ($(BACKEND),pd)
all: loader-padded.img
controller.o: $(X86_EXAMPLE)/controller.c $(EXAMPLE)/boot.h Makefile
	$(CC) $(CFLAGS) -DBOOT_COUNT=$(BOOT_COUNT) -c $< -o $@
controller.elf: controller.o $(SDK_BOARD)/lib/libmicrokit.a
	$(LD) -L$(SDK_BOARD)/lib $< -lmicrokit -Tmicrokit.ld -o $@
bench.system: $(X86_EXAMPLE)/meta.py Makefile
	python3 $< --count $(BOOT_COUNT) --cpu $(RECEIVER_CPU) --controller-cpu $(SOURCE_CPU) --output $@
loader.img: receiver.elf controller.elf bench.system
	$(PROJECT_ROOT)/dep/microkit/target/debug/microkit bench.system --search-path . --board x86_64_generic --config $(MICROKIT_CONFIG) -o $@ -r report.txt
loader-padded.img: loader.img $(PROJECT_ROOT)/scripts/pad_boot_module.py
	python3 $(PROJECT_ROOT)/scripts/pad_boot_module.py --input $< --output $@
else ifeq ($(BACKEND),kvm)
all: receiver.elf guest-32.elf boot-kvm boot-kvm-analysis
guest-32.elf: receiver.elf
	cp $< $@
	python3 $(UK)/support/scripts/multiboot.py $@
boot-kvm: $(X86_EXAMPLE)/kvm_host.c $(PROJECT_ROOT)/examples/bench_uk_delivery/x86/host.c $(EXAMPLE)/boot.h
	/usr/bin/gcc -O3 -g -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
	 -mgeneral-regs-only -mno-red-zone -pthread -static -DBENCH_SOURCE=1 -DBENCH_LINUX_HOST=1 -DFREQUENCY_PROBE=0 \
	 -DRAM_SIZE=0x800000UL -I$(PROJECT_ROOT)/examples/bench_uk_delivery $< -o $@
else ifeq ($(BACKEND),linuxu)
all: receiver.elf boot-linuxu
boot-linuxu: $(X86_EXAMPLE)/linuxu_host.c $(EXAMPLE)/boot.h
	/usr/bin/gcc -O3 -g -std=gnu11 -Wall -Wextra -Werror -static $< -o $@
else
$(error invalid BACKEND)
endif

boot-kvm-analysis: $(X86_EXAMPLE)/kvm_host.c $(PROJECT_ROOT)/examples/bench_uk_delivery/x86/host.c $(EXAMPLE)/boot.h
	/usr/bin/gcc -O3 -g -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
	 -mgeneral-regs-only -mno-red-zone -pthread -static -DBENCH_SOURCE=1 -DBENCH_LINUX_HOST=1 -DFREQUENCY_PROBE=0 \
	 -DBOOT_ANALYSIS=1 -DRAM_SIZE=0x800000UL -I$(PROJECT_ROOT)/examples/bench_uk_delivery $< -o $@
