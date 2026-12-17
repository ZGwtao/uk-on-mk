# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

ARCH := aarch64
CC := clang
LD := ld.lld
AR := llvm-ar
RANLIB := llvm-ranlib
OBJCOPY := llvm-objcopy
BOARD_DIR := $(MICROKIT_SDK)/board/$(MICROKIT_BOARD)/$(MICROKIT_CONFIG)
CFLAGS := -target aarch64-none-elf -mcpu=cortex-a53 -mstrict-align -mno-outline-atomics \
          -mgeneral-regs-only -DPRINTF_DISABLE_SUPPORT_FLOAT -DPRINTF_DISABLE_SUPPORT_EXPONENTIAL -ffreestanding -nostdlib -g -O3 -std=gnu11 \
          -Wall -Werror -Wno-unused-parameter -Wno-unused-function \
          -I$(BOARD_DIR)/include -I$(EXAMPLE) -I. -DBOARD_$(MICROKIT_BOARD) \
          -DBENCH_DURATION_MS=$(BENCH_DURATION_MS) -DBENCH_SAMPLES=$(BENCH_SAMPLES) \
          -DBENCH_REPEATS=$(BENCH_REPEATS) -MD -MP
GUEST_CFLAGS := $(CFLAGS)
LDFLAGS := -L$(BOARD_DIR)/lib
LIBS := -lmicrokit -Tmicrokit.ld
vpath %.c $(EXAMPLE) $(LIBVMM)

CHECK_BENCH_FLAGS := .bench_flags-$(BENCH_DURATION_MS)-$(BENCH_SAMPLES)-$(BENCH_REPEATS)
$(CHECK_BENCH_FLAGS):
	rm -f .bench_flags-*
	touch $@
source.o pd.o work.o vmm.o guest_main.o guest_work.o: $(CHECK_BENCH_FLAGS)

all: loader.img

source.o: $(EXAMPLE)/source.c $(EXAMPLE)/bench.h Makefile
	$(CC) $(CFLAGS) -DBACKEND_VM=$(if $(filter vm lr,$(BACKEND)),1,0) -DBACKEND_LR=$(if $(filter lr,$(BACKEND)),1,0) -c $< -o $@

%.o: $(EXAMPLE)/%.c $(EXAMPLE)/bench.h Makefile
	$(CC) $(CFLAGS) -c $< -o $@

source.elf: source.o $(BOARD_DIR)/lib/libmicrokit.a
	$(LD) $(LDFLAGS) source.o $(LIBS) -o $@

UK := $(ROOT)/dep/unikraft
UK_BUILD := $(CURDIR)/uk
UK_IMAGE := $(UK_BUILD)/ukdelivery_$(if $(filter pd,$(BACKEND)),default,qemu)-arm64

$(UK_BUILD)/.config: $(EXAMPLE)/app/defconfig.common $(EXAMPLE)/app/defconfig.$(BACKEND) Makefile
	mkdir -p $(UK_BUILD)
	cat $(EXAMPLE)/app/defconfig.common $(EXAMPLE)/app/defconfig.$(BACKEND) > $(UK_BUILD)/defconfig
ifeq ($(BACKEND),vm)
	printf '# CONFIG_LIBUKINTCTLR_GICV$(if $(filter maaxboard,$(MICROKIT_BOARD)),2,3) is not set\nCONFIG_LIBUKINTCTLR_GICV$(if $(filter maaxboard,$(MICROKIT_BOARD)),3,2)=y\n' >> $(UK_BUILD)/defconfig
endif
	$(MAKE) -C $(UK) A=$(EXAMPLE)/app O=$(UK_BUILD) C=$@ UK_DEFCONFIG=$(UK_BUILD)/defconfig CROSS_COMPILE=aarch64-none-elf- defconfig

.PHONY: uk-build
uk-build: $(UK_BUILD)/.config
	env -u BUILD_DIR -u MAKEFLAGS -u MAKEOVERRIDES $(MAKE) -C $(UK) A=$(EXAMPLE)/app O=$(UK_BUILD) C=$(UK_BUILD)/.config CROSS_COMPILE=aarch64-none-elf- SDDF=$(SDDF) BOARD_DIR=$(BOARD_DIR) SDDF_UTIL_LIB=$(CURDIR)/libsddf_util_debug.a -j6

SDDF_CUSTOM_LIBC := 1
CFLAGS += -I$(LIBVMM)/include -I$(SDDF)/include -I$(SDDF)/include/microkit \
          -I$(SDDF)/include/sddf/util/custom_libc -include $(EXAMPLE)/sddf-compat.h
include $(SDDF)/util/util.mk
SDDF_ASM_OBJS := $(addprefix util/custom_libc/,$(notdir $(patsubst %.S,%.o,$(wildcard $(SDDF)/util/custom_libc/aarch64/*.S))))
$(SDDF_ASM_OBJS): CFLAGS := $(filter-out -mgeneral-regs-only,$(CFLAGS))
uk-build: libsddf_util_debug.a

ifeq ($(BACKEND),pd)
receiver.elf: uk-build
	cp $(UK_IMAGE) $@
else ifeq ($(BACKEND),vm)
include $(LIBVMM)/vmm.mk

vmm.o: guest_entry.h

guest_entry.h: uk-build
	python $(EXAMPLE)/elf_entry.py $(UK_IMAGE).dbg $@

guest.bin: uk-build
	$(OBJCOPY) --update-section .uk_bootinfo=$(UK_IMAGE).bootinfo $(UK_IMAGE).dbg guest.elf
	$(OBJCOPY) -O binary guest.elf $@

vm.dtb: $(EXAMPLE)/guest_dtb.py
	python $< --board $(MICROKIT_BOARD) --output vm.dts
	dtc -I dts -O dtb vm.dts -o $@

guest_image.o: guest.bin
	$(OBJCOPY) -I binary -O elf64-littleaarch64 -B aarch64 $< $@

dtb_image.o: vm.dtb
	$(OBJCOPY) -I binary -O elf64-littleaarch64 -B aarch64 $< $@

receiver.elf: vmm.o guest_image.o dtb_image.o libvmm.a libsddf_util_debug.a $(BOARD_DIR)/lib/libmicrokit.a
	$(LD) $(LDFLAGS) vmm.o guest_image.o dtb_image.o --start-group libvmm.a libsddf_util_debug.a $(LIBS) --end-group -o $@
else
$(error BACKEND must be pd or vm)
endif

bench.system: $(EXAMPLE)/meta.py Makefile
	python $(EXAMPLE)/meta.py --backend $(BACKEND) --board $(MICROKIT_BOARD) --output $@

loader.img report.txt &: source.elf receiver.elf bench.system $(MICROKIT_TOOL)
	$(MICROKIT_TOOL) bench.system --search-path . --board $(MICROKIT_BOARD) \
	    --config $(MICROKIT_CONFIG) -o loader.img -r report.txt

qemu: loader.img
	qemu-system-aarch64 -machine virt,virtualization=on -cpu cortex-a53 -m 2G \
	    -smp 4 -nographic -serial mon:stdio \
	    -device loader,file=loader.img,addr=0x70000000,cpu-num=0

clean::
	rm -f *.o *.d *.elf *.bin *.a loader.img report.txt bench.system

-include *.d
.PHONY: all qemu clean
