/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#include "host.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

const char *backend_name = "linux-kvm";
extern unsigned char _binary_guest_bin_start[];
extern unsigned char _binary_guest_bin_end[];
static int kvm_fd, vm_fd, vcpu_fd;
static struct kvm_run *run;
static unsigned char *ram;

static void checked_ioctl(int fd, unsigned long request, unsigned long argument, const char *operation)
{
    if (ioctl(fd, request, argument) < 0) {
        fail(operation);
    }
}

static struct kvm_segment segment(unsigned selector, unsigned type, bool code)
{
    return (struct kvm_segment) {
        .base = 0,
        .limit = 0xffffffff,
        .selector = selector,
        .type = type,
        .present = 1,
        .s = 1,
        .g = 1,
        .l = code,
        .db = !code,
    };
}

void backend_setup(void)
{
    kvm_fd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
    if (kvm_fd < 0) {
        fail("open /dev/kvm (check KVM module and permissions)");
    }

    if (ioctl(kvm_fd, KVM_GET_API_VERSION, 0) != KVM_API_VERSION) {
        fail("unsupported KVM API");
    }

    if (ioctl(kvm_fd, KVM_CHECK_EXTENSION, KVM_CAP_SIGNAL_MSI) <= 0) {
        fail("KVM_CAP_SIGNAL_MSI unavailable");
    }

    vm_fd = ioctl(kvm_fd, KVM_CREATE_VM, 0);
    if (vm_fd < 0) {
        fail("KVM_CREATE_VM");
    }

    checked_ioctl(vm_fd, KVM_SET_TSS_ADDR, 0xfffbd000, "KVM_SET_TSS_ADDR");
    checked_ioctl(vm_fd, KVM_CREATE_IRQCHIP, 0, "KVM_CREATE_IRQCHIP");
    ram = mmap(NULL, 0x200000, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (ram == MAP_FAILED) {
        fail("guest RAM mmap");
    }

    memset(ram, 0, 0x200000);
    struct kvm_userspace_memory_region memory = {
        .slot = 0,
        .guest_phys_addr = 0,
        .memory_size = 0x200000,
        .userspace_addr = (uintptr_t)ram,
    };
    checked_ioctl(vm_fd, KVM_SET_USER_MEMORY_REGION, (uintptr_t)&memory, "KVM_SET_USER_MEMORY_REGION RAM");
    memory.slot = 1;
    memory.guest_phys_addr = SHARED_ADDRESS;
    memory.userspace_addr = (uintptr_t)shared;
    checked_ioctl(vm_fd, KVM_SET_USER_MEMORY_REGION, (uintptr_t)&memory, "KVM_SET_USER_MEMORY_REGION journal");
    size_t size = _binary_guest_bin_end - _binary_guest_bin_start;
    if (size >= 0x100000) {
        fail("guest binary exceeds code area");
    }

    memcpy(ram + GUEST_ADDRESS, _binary_guest_bin_start, size);
    /* Identity map 4 GiB with 2-MiB pages; APIC MMIO is uncached. */
    uint64_t *pml4 = (uint64_t *)(ram + 0x1000);
    uint64_t *pdpt = (uint64_t *)(ram + 0x2000);
    pml4[0] = 0x2003;
    for (unsigned table = 0; table < 4; table++) {
        pdpt[table] = (0x3000 + table * 0x1000) | 3;
        uint64_t *pd = (uint64_t *)(ram + 0x3000 + table * 0x1000);
        for (unsigned page = 0; page < 512; page++) {
            uint64_t address = ((uint64_t)table * 512 + page) * 0x200000;
            pd[page] = address | 0x83;
            if (address == 0xfee00000) {
                pd[page] |= 0x18;
            }
        }
    }
}

static void setup_vcpu(void)
{
    vcpu_fd = ioctl(vm_fd, KVM_CREATE_VCPU, 0);
    if (vcpu_fd < 0) {
        fail("KVM_CREATE_VCPU");
    }

    size_t cpuid_size = sizeof(struct kvm_cpuid2) + 256 * sizeof(struct kvm_cpuid_entry2);
    struct kvm_cpuid2 *cpuid = calloc(1, cpuid_size);
    if (!cpuid) {
        fail("CPUID allocation");
    }

    cpuid->nent = 256;
    checked_ioctl(kvm_fd, KVM_GET_SUPPORTED_CPUID, (uintptr_t)cpuid, "KVM_GET_SUPPORTED_CPUID");
    checked_ioctl(vcpu_fd, KVM_SET_CPUID2, (uintptr_t)cpuid, "KVM_SET_CPUID2");
    free(cpuid);
    struct kvm_sregs sregs;
    checked_ioctl(vcpu_fd, KVM_GET_SREGS, (uintptr_t)&sregs, "KVM_GET_SREGS");
    sregs.cr3 = 0x1000;
    sregs.cr4 = 1U << 5;
    sregs.cr0 = 0x80010033;
    sregs.efer = 0x500;
    sregs.cs = segment(8, 11, true);
    sregs.ds = sregs.es = sregs.fs = sregs.gs = sregs.ss = segment(16, 3, false);
    checked_ioctl(vcpu_fd, KVM_SET_SREGS, (uintptr_t)&sregs, "KVM_SET_SREGS");
    struct kvm_regs regs = { .rip = GUEST_ADDRESS, .rsp = 0x1f0000, .rflags = 2 };
    checked_ioctl(vcpu_fd, KVM_SET_REGS, (uintptr_t)&regs, "KVM_SET_REGS");
    int run_size = ioctl(kvm_fd, KVM_GET_VCPU_MMAP_SIZE, 0);
    if (run_size < (int)sizeof(struct kvm_run)) {
        fail("KVM_GET_VCPU_MMAP_SIZE");
    }

    run = mmap(NULL, run_size, PROT_READ | PROT_WRITE, MAP_SHARED, vcpu_fd, 0);
    if (run == MAP_FAILED) {
        fail("KVM_RUN mmap");
    }
}

void backend_receiver(void)
{
    setup_vcpu();
    for (;;) {
        int result = ioctl(vcpu_fd, KVM_RUN, 0);
        if (result < 0 && errno == EINTR) {
            continue;
        }

        if (result < 0) {
            fail("KVM_RUN");
        }

        fprintf(stderr, "Unexpected KVM exit: %u, guest error=%llu\n", run->exit_reason,
                (unsigned long long)atomic_load(&shared->error));
        fail("guest exited to userspace (expected uninterrupted KVM_RUN)");
    }
}

void backend_deliver(void)
{
    struct kvm_msi msi = { .address_lo = 0xfee00000, .data = BENCH_IRQ };
    int result = ioctl(vm_fd, KVM_SIGNAL_MSI, &msi);
    if (result != 1) {
        fail("KVM_SIGNAL_MSI did not deliver to the single vCPU");
    }
}

void backend_describe(void)
{
    puts("PATH,KVM_SIGNAL_MSI,in-kernel-irqchip,APIC-ID-0,vector-64,guest-xAPIC-MMIO-EOI");
    puts("LIMIT,APICv-posted-interrupt-and-EOI-acceleration-follow-host-kernel-configuration");
}
