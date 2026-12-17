# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
ARCH := x86_64
CC := clang
LD := ld.lld
AR := llvm-ar
RANLIB := llvm-ranlib
SDK_BOARD := $(MICROKIT_SDK)/board/x86_64_generic_vtx/$(MICROKIT_CONFIG)
BOARD_DIR := $(SDK_BOARD)
SDDF := $(PROJECT_ROOT)/dep/libvmm/dep/sddf
LIBVMM := $(PROJECT_ROOT)/dep/libvmm
GUEST_ELF ?= $(EXAMPLE)/build/x86_64_generic/$(MICROKIT_CONFIG)/kvm/guest.elf
CFLAGS := -target x86_64-none-elf -march=x86-64-v2 -ffreestanding -nostdlib -mno-red-zone \
 -O3 -g -std=gnu11 -Wall -Werror -Wno-unused-function -Wno-unused-parameter \
 -I$(EXAMPLE) -I$(SDK_BOARD)/include -I$(LIBVMM)/include -I. -DBENCH_SOURCE=1 \
 -DBACKEND_LIBVMM=1 -DBACKEND_VM=1 -DBENCH_DURATION_MS=$(BENCH_DURATION_MS) \
 -DBENCH_SAMPLES=$(BENCH_SAMPLES) -DBENCH_REPEATS=$(BENCH_REPEATS) -DBENCH_FULL_STATS=1
SDDF_CUSTOM_LIBC := 1
CFLAGS += -I$(SDDF)/include -I$(SDDF)/include/microkit \
 -I$(SDDF)/include/sddf/util/custom_libc -include $(EXAMPLE)/sddf-compat.h \
 -DPRINTF_DISABLE_SUPPORT_FLOAT -DPRINTF_DISABLE_SUPPORT_EXPONENTIAL
include $(SDDF)/util/util.mk
vpath %.c $(LIBVMM)
include $(LIBVMM)/vmm.mk

all: loader.img loader-padded.img
source.o: $(EXAMPLE)/source.c $(EXAMPLE)/bench.h Makefile
	$(CC) $(filter-out -march=x86-64-v2,$(CFLAGS)) -mgeneral-regs-only -c $< -o $@
source.elf: source.o $(SDK_BOARD)/lib/libmicrokit.a
	$(LD) -L$(SDK_BOARD)/lib source.o -lmicrokit -Tmicrokit.ld -o $@
guest.bin guest_boot.h &: $(GUEST_ELF) $(X86_EXAMPLE)/prepare_libvmm.py
	python3 $(X86_EXAMPLE)/prepare_libvmm.py $< --image guest.bin --header guest_boot.h
images.S: guest.bin
	printf '%s\n' '.section .rodata' '.global _binary_guest_bin_start' '_binary_guest_bin_start:' '.incbin "guest.bin"' '.global _binary_guest_bin_end' '_binary_guest_bin_end:' '.section .note.GNU-stack,"",@progbits' > $@
images.o: images.S
	$(CC) -target x86_64-none-elf -c $< -o $@
vmm.o: $(X86_EXAMPLE)/vmm.c guest_boot.h $(EXAMPLE)/bench.h Makefile
	$(CC) $(CFLAGS) -c $< -o $@
vmm.elf: vmm.o images.o libvmm.a libsddf_util_debug.a
	$(LD) -L$(SDK_BOARD)/lib vmm.o images.o --start-group -lmicrokit libvmm.a libsddf_util_debug.a --end-group -Tmicrokit.ld -o $@
bench.system: $(X86_EXAMPLE)/meta_libvmm.py Makefile
	python3 $< --receiver-cpu $(RECEIVER_CPU) --source-cpu $(SOURCE_CPU) --output $@
loader.img report.txt &: source.elf vmm.elf bench.system
	$(PROJECT_ROOT)/dep/microkit/target/debug/microkit bench.system --search-path . --board x86_64_generic_vtx --config $(MICROKIT_CONFIG) -o loader.img -r report.txt
loader-padded.img: loader.img $(PROJECT_ROOT)/scripts/pad_boot_module.py
	python3 $(PROJECT_ROOT)/scripts/pad_boot_module.py --input $< --output $@
