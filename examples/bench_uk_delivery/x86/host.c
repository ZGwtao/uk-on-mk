/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#define _GNU_SOURCE
#include "host.h"
#include "bench.h"
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/kvm.h>
#if FREQUENCY_PROBE
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include "frequency.h"
#endif
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#ifndef RAM_SIZE
#define RAM_SIZE 0x08000000UL
#endif
static int system_fd, vm_fd, cpu_fd;
static struct kvm_run *run;
static unsigned char *ram;
static bench_shared *state = (void *)SHARED_ADDRESS;
static unsigned receiver_cpu = 2, source_cpu = 4;
static uintptr_t guest_entry;
static uint64_t boot_exits, timed_exits;
static unsigned rtc_register;
static pthread_t cpu_thread;
static bool journal_ready;
static bool trace_boot;
static _Atomic unsigned receiver_apic;

static void fail(const char *reason)
{
    fprintf(stderr, "KVMUK|FAIL: %s: %s\n", reason, strerror(errno));
    if (journal_ready) {
        uint64_t length = atomic_load(&state->log_length);
        if (length > sizeof(state->log)) {
            length = sizeof(state->log);
        }
        fwrite(state->log, 1, length, stderr);
    }
    exit(1);
}

static void pin(unsigned cpu)
{
    cpu_set_t mask;
    CPU_ZERO(&mask);
    CPU_SET(cpu, &mask);
    if (sched_setaffinity(0, sizeof(mask), &mask)) {
        fail("CPU affinity");
    }
}

static void checked(int fd, unsigned long op, uintptr_t arg, const char *name)
{
    if (ioctl(fd, op, arg) < 0) {
        fail(name);
    }
}

static uint64_t wall_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts)) {
        fail("CLOCK_MONOTONIC_RAW");
    }
    return (uint64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static uint64_t measure_tsc(void)
{
    uint64_t values[3];
    for (unsigned i = 0; i < 3; i++) {
        uint64_t ns = wall_ns(), tick = bench_raw_now();
        while (wall_ns() - ns < 50000000) {}
        uint64_t end = bench_raw_now(), end_ns = wall_ns();
        values[i] = (uint64_t)((__uint128_t)(end - tick) * 1000000000 / (end_ns - ns));
    }
    for (unsigned i = 0; i < 3; i++) {
        for (unsigned j = i + 1; j < 3; j++) {
            if (values[i] > values[j]) {
                uint64_t value = values[i];
                values[i] = values[j];
                values[j] = value;
            }
        }
    }
    return values[1];
}

static void load_guest(const char *path)
{
    FILE *file = fopen(path, "rb");
    Elf64_Ehdr header;
    if (!file || fread(&header, sizeof(header), 1, file) != 1) {
        fail("guest ELF header");
    }
    if (memcmp(header.e_ident, ELFMAG, SELFMAG) || header.e_machine != EM_X86_64) {
        fail("expected x86_64 guest ELF");
    }
    for (unsigned i = 0; i < header.e_phnum; i++) {
        Elf64_Phdr ph;
        if (fseek(file, header.e_phoff + i * header.e_phentsize, SEEK_SET)) {
            fail("ELF program header seek");
        }
        if (fread(&ph, sizeof(ph), 1, file) != 1) {
            fail("ELF program header");
        }
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) {
            continue;
        }
        if (ph.p_paddr >= RAM_SIZE || ph.p_memsz > RAM_SIZE - ph.p_paddr) {
            fail("guest segment outside RAM");
        }
        if (ph.p_filesz > ph.p_memsz) {
            fail("guest filesz exceeds memsz");
        }
        if (fseek(file, ph.p_offset, SEEK_SET)) {
            fail("ELF segment seek");
        }
        if (fread(ram + ph.p_paddr, 1, ph.p_filesz, file) != ph.p_filesz) {
            fail("ELF segment data");
        }
    }
    fclose(file);
    guest_entry = header.e_entry;
}

static struct kvm_segment segment(unsigned selector, unsigned type)
{
    return (struct kvm_segment) {
        .base = 0, .limit = 0xffffffff, .selector = selector, .type = type, .present = 1, .s = 1, .g = 1, .db = 1
    };
}

static void set_cpuid(void)
{
    struct kvm_cpuid2 *cpuid = calloc(1, sizeof(*cpuid) + 256 * sizeof(struct kvm_cpuid_entry2));
    if (!cpuid) {
        fail("CPUID allocation");
    }
    cpuid->nent = 254;
    checked(system_fd, KVM_GET_SUPPORTED_CPUID, (uintptr_t)cpuid, "KVM_GET_SUPPORTED_CPUID");
    /* The guest has one vCPU. Host APIC IDs cannot index its one-entry per-CPU area. */
    for (unsigned i = 0; i < cpuid->nent; i++) {
        struct kvm_cpuid_entry2 *entry = &cpuid->entries[i];
        if (entry->function == 1) {
            entry->ebx &= 0x00ffffff;
        }

        if (entry->function == 0x0b || entry->function == 0x1f) {
            entry->edx = 0;
        }
    }
    struct kvm_cpuid_entry2 *top = NULL, *freq = NULL;
    for (unsigned i = 0; i < cpuid->nent; i++) {
        if (cpuid->entries[i].function == 0x40000000) {
            top = &cpuid->entries[i];
        }
        if (cpuid->entries[i].function == 0x40000010) {
            freq = &cpuid->entries[i];
        }
    }
    if (!top) {
        top = &cpuid->entries[cpuid->nent++];
    }
    if (!freq) {
        freq = &cpuid->entries[cpuid->nent++];
    }
    *top = (struct kvm_cpuid_entry2) {
        .function = 0x40000000,
        .eax = 0x40000010,
        .ebx = 0x4b4d564b,
        .ecx = 0x564b4d56,
        .edx = 0x4d,
    };
    *freq = (struct kvm_cpuid_entry2) {
        .function = 0x40000010,
        .eax = atomic_load(&state->clock_hz) / 1000,
    };
    checked(cpu_fd, KVM_SET_CPUID2, (uintptr_t)cpuid, "KVM_SET_CPUID2");
    free(cpuid);
}

static void setup(const char *path)
{
    system_fd = open("/dev/kvm", O_RDWR | O_CLOEXEC);
    if (system_fd < 0) {
        fail("open /dev/kvm");
    }
    if (ioctl(system_fd, KVM_GET_API_VERSION, 0) != KVM_API_VERSION) {
        fail("KVM API version");
    }
    vm_fd = ioctl(system_fd, KVM_CREATE_VM, 0);
    if (vm_fd < 0) {
        fail("KVM_CREATE_VM");
    }
    checked(vm_fd, KVM_SET_TSS_ADDR, 0xfffbd000, "KVM_SET_TSS_ADDR");
    checked(vm_fd, KVM_CREATE_IRQCHIP, 0, "KVM_CREATE_IRQCHIP");
    struct kvm_pit_config pit = { 0 };
    checked(vm_fd, KVM_CREATE_PIT2, (uintptr_t)&pit, "KVM_CREATE_PIT2");
    ram = mmap(NULL, RAM_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (ram == MAP_FAILED) {
        fail("RAM mmap");
    }
#if BOOT_ANALYSIS
    prepare_boot_ram(ram, RAM_SIZE);
#endif
    struct kvm_userspace_memory_region region = {
        .slot = 0,
        .guest_phys_addr = 0,
        .memory_size = RAM_SIZE,
        .userspace_addr = (uintptr_t)ram,
    };
    checked(vm_fd, KVM_SET_USER_MEMORY_REGION, (uintptr_t)&region, "KVM RAM");
    region.slot = 1;
    region.guest_phys_addr = SHARED_ADDRESS;
    region.memory_size = 0x200000;
    region.userspace_addr = (uintptr_t)state;
    checked(vm_fd, KVM_SET_USER_MEMORY_REGION, (uintptr_t)&region, "KVM journal");
    load_guest(path);
    uint32_t *mb = (void *)(ram + 0x8000);
    mb[0] = (1U << 0) | (1U << 2) | (1U << 6) | (1U << 9);
    mb[1] = 640;
    mb[2] = RAM_SIZE / 1024 - 1024;
    mb[4] = 0x9100;
    strcpy((char *)ram + 0x9100, "ukdelivery");
    mb[11] = 24;
    mb[12] = 0x9000;
    struct __attribute__((packed)) {
        uint32_t size;
        uint64_t address, length;
        uint32_t type;
    } memory = { 20, 0x100000, RAM_SIZE - 0x100000, 1 };
    memcpy(ram + 0x9000, &memory, sizeof(memory));
    mb[16] = 0x9200;
    strcpy((char *)ram + 0x9200, "ukdelivery-kvm");
    uint64_t *gdt = (void *)(ram + 0x7000);
    gdt[1] = 0x00cf9b000000ffff;
    gdt[2] = 0x00cf93000000ffff;
    cpu_fd = ioctl(vm_fd, KVM_CREATE_VCPU, 0);
    if (cpu_fd < 0) {
        fail("KVM_CREATE_VCPU");
    }
    set_cpuid();
    struct kvm_sregs sregs;
    checked(cpu_fd, KVM_GET_SREGS, (uintptr_t)&sregs, "KVM_GET_SREGS");
    sregs.cs = segment(8, 11);
    sregs.ds = sregs.es = sregs.fs = sregs.gs = sregs.ss = segment(16, 3);
    sregs.gdt.base = 0x7000;
    sregs.gdt.limit = 23;
    sregs.cr0 = 0x31;
    sregs.cr3 = 0;
    sregs.cr4 = 0;
    sregs.efer = 0;
    checked(cpu_fd, KVM_SET_SREGS, (uintptr_t)&sregs, "KVM_SET_SREGS");
    struct kvm_regs regs = { .rip = guest_entry, .rsp = 0x7f00, .rax = 0x2badb002, .rbx = 0x8000, .rflags = 2 };
    checked(cpu_fd, KVM_SET_REGS, (uintptr_t)&regs, "KVM_SET_REGS");
    int size = ioctl(system_fd, KVM_GET_VCPU_MMAP_SIZE, 0);
    if (size < (int)sizeof(*run)) {
        fail("KVM_GET_VCPU_MMAP_SIZE");
    }
    run = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, cpu_fd, 0);
    if (run == MAP_FAILED) {
        fail("KVM_RUN mmap");
    }
}

static unsigned char bcd(unsigned value)
{
    return (value / 10) * 16 + value % 10;
}

static unsigned char rtc_value(void)
{
    time_t now = time(NULL);
    struct tm tm;
    gmtime_r(&now, &tm);
    switch (rtc_register & 0x7f) {
    case 0:
        return bcd(tm.tm_sec);
    case 2:
        return bcd(tm.tm_min);
    case 4:
        return bcd(tm.tm_hour);
    case 6:
        return bcd(tm.tm_wday + 1);
    case 7:
        return bcd(tm.tm_mday);
    case 8:
        return bcd(tm.tm_mon + 1);
    case 9:
        return bcd((tm.tm_year + 1900) % 100);
    case 0x0a:
        return 0x20;
    case 0x0b:
        return 2;
    case 0x0d:
        return 0x80;
    case 0x32:
        return bcd((tm.tm_year + 1900) / 100);
    default:
        return 0;
    }
}

static void *vcpu_main(void *arg)
{
    pin(receiver_cpu);
    unsigned a = 1, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
    atomic_store(&receiver_apic, b >> 24);
    if (trace_boot) {
        struct kvm_guest_debug debug = { .control = KVM_GUESTDBG_ENABLE | KVM_GUESTDBG_SINGLESTEP };
        checked(cpu_fd, KVM_SET_GUEST_DEBUG, (uintptr_t)&debug, "single step");
    }
    while (!atomic_load(&state->host_finished)) {
        int result = ioctl(cpu_fd, KVM_RUN, 0);
        if (result < 0 && errno == EINTR) {
            continue;
        }
        if (result < 0) {
            fail("KVM_RUN");
        }
        if (run->exit_reason == KVM_EXIT_DEBUG && trace_boot) {
            struct kvm_regs registers;
            checked(cpu_fd, KVM_GET_REGS, (uintptr_t)&registers, "trace registers");
            fprintf(stderr, "TRACE,%llx,%llx,%llx\n", (unsigned long long)registers.rip,
                    (unsigned long long)registers.rsp, (unsigned long long)registers.rax);
            continue;
        }
        boot_exits++;
        if (atomic_load(&state->command) && !atomic_load(&state->stop)) {
            timed_exits++;
        }
        if (run->exit_reason != KVM_EXIT_IO) {
            struct kvm_regs regs;
            checked(cpu_fd, KVM_GET_REGS, (uintptr_t)&regs, "fault registers");
            fprintf(stderr, "KVMUK exit=%u rip=%llx error=%llu\n", run->exit_reason, (unsigned long long)regs.rip,
                    (unsigned long long)atomic_load(&state->error));
            fail("unexpected guest exit");
        }
        unsigned char *data = (unsigned char *)run + run->io.data_offset;
        if (run->io.direction == KVM_EXIT_IO_OUT) {
            if (run->io.port == 0x70) {
                rtc_register = data[0];
            } else if (run->io.port == 0xe9) {
                fwrite(data, run->io.size, run->io.count, stderr);
            }
        } else {
            memset(data, 0xff, run->io.size * run->io.count);
            if (run->io.port == 0x71) {
                data[0] = rtc_value();
            }
        }
    }
    return NULL;
}

void microkit_notify(unsigned channel)
{
    static uint64_t previous, relayed;
    uint64_t command = atomic_load(&state->command);
    if (command != previous) {
        previous = command;
        relayed = 0;
    }
    uint64_t available = atomic_load_explicit(&state->published, memory_order_acquire);
    uint64_t now = bench_raw_now();
    while (relayed < available) {
        atomic_store_explicit(&state->events[relayed++].relay, now, memory_order_release);
    }
    struct kvm_msi irq = { .address_lo = 0xfee00000, .data = BENCH_VECTOR };
    if (ioctl(vm_fd, KVM_SIGNAL_MSI, &irq) != 1) {
        fail("KVM_SIGNAL_MSI");
    }
}

#if FREQUENCY_PROBE
static frequency_state *probe = (frequency_state *)FREQUENCY_ADDRESS;
static int msr_fd = -1, cycles_fd = -1, reference_fd = -1;
static uint64_t read_msr(unsigned address)
{
    uint64_t value = 0;
    if (pread(msr_fd, &value, sizeof(value), address) != sizeof(value)) {
        probe->error = errno ? errno : 1001;
    }

    return value;
}

void frequency_host_capture(void)
{
    uint64_t request = atomic_load_explicit(&probe->request, memory_order_acquire);
    if (probe->operation == 2) {
        ioctl(cycles_fd, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
        atomic_store_explicit(&probe->acknowledged, request, memory_order_release);
        return;
    }
    frequency_snapshot *snapshot = &probe->snapshot[(request - 1) & 1];
    if (probe->supported) {
        struct {
            uint64_t count, enabled, running, cycles, reference;
        } values;
        snapshot->before = bench_now();
        snapshot->aperf = read_msr(MSR_APERF);
        snapshot->mperf = read_msr(MSR_MPERF);
        ssize_t size = read(cycles_fd, &values, sizeof(values));
        if (size != sizeof(values) || values.count != 2) {
            probe->error = errno ? errno : 1002;
        } else {
            snapshot->cycles = values.cycles;
            snapshot->reference = values.reference;
            snapshot->enabled = values.enabled;
            snapshot->running = values.running;
        }

        snapshot->after = bench_now();
        snapshot->progress = atomic_load_explicit(&state->progress, memory_order_relaxed);
    }

    atomic_store_explicit(&probe->acknowledged, request, memory_order_release);
}

void frequency_host_setup(void)
{
    frequency_capabilities(probe);
    probe->apic = atomic_load(&receiver_apic);
    if (probe->supported) {
        char name[64];
        snprintf(name, sizeof(name), "/dev/cpu/%u/msr", receiver_cpu);
        msr_fd = open(name, O_RDONLY | O_CLOEXEC);
        if (msr_fd < 0) {
            fail("open receiver MSR device; run as root with msr module loaded");
        }

        probe->perf_control = read_msr(0x199);
        probe->perf_status = read_msr(0x198);
        probe->misc_enable = read_msr(0x1a0);
        if (probe->hwp_supported) {
            probe->hwp_enabled = read_msr(0x770);
            if (probe->hwp_enabled & 1) {
                probe->hwp_request = read_msr(0x774);
            }
        }

        struct perf_event_attr attr = { 0 };
        attr.type = PERF_TYPE_HARDWARE;
        attr.size = sizeof(attr);
        attr.config = PERF_COUNT_HW_CPU_CYCLES;
        attr.disabled = 1;
        attr.pinned = 1;
        attr.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        /* System-wide on the pinned receiver CPU, including kernel and guest.
         * The perf subsystem allocates counters without overriding the NMI
         * watchdog or other kernel-owned PMU state. */
        cycles_fd = syscall(SYS_perf_event_open, &attr, -1, receiver_cpu, -1, PERF_FLAG_FD_CLOEXEC);
        if (cycles_fd < 0) {
            fail("perf_event_open CPU cycles");
        }

        attr.config = PERF_COUNT_HW_REF_CPU_CYCLES;
        attr.disabled = 0;
        attr.pinned = 0;
        reference_fd = syscall(SYS_perf_event_open, &attr, -1, receiver_cpu, cycles_fd, PERF_FLAG_FD_CLOEXEC);
        if (reference_fd < 0) {
            fail("perf_event_open reference cycles");
        }

        if (ioctl(cycles_fd, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP)) {
            fail("enable perf counter group");
        }

        probe->width = 64; /* perf returns extended, overflow-accounted counts. */
    }
}
#endif

static void interrupted(int number)
{
}

#if KVM_STATS
#include "kvm_stats.h"
#endif

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 4) {
        fprintf(stderr, "Usage: %s guest.elf [receiver_cpu source_cpu]\n", argv[0]);
        return 2;
    }
    if (argc == 4) {
        receiver_cpu = strtoul(argv[2], NULL, 0);
        source_cpu = strtoul(argv[3], NULL, 0);
    }
    trace_boot = getenv("UK_KVM_TRACE") != NULL;
    setvbuf(stdout, NULL, _IONBF, 0);
    pin(source_cpu);
    void *memory = mmap((void *)SHARED_ADDRESS, 0x200000, PROT_READ | PROT_WRITE,
                        MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (memory == MAP_FAILED) {
        fail("shared journal mmap");
    }
    journal_ready = true;
    atomic_store(&state->clock_hz, measure_tsc());
    setup(argv[1]);
    struct sigaction action = { .sa_handler = interrupted };
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGUSR2, &action, NULL)) {
        fail("SIGUSR2");
    }
    if (pthread_create(&cpu_thread, NULL, vcpu_main, NULL)) {
        fail("vcpu thread");
    }
    printf("PATH,Unikraft,KVM_SIGNAL_MSI,in-kernel-irqchip,APIC-ID-0,vector-%u\n", BENCH_VECTOR);
    printf("HOSTCPUS,%u,%u\n", receiver_cpu, source_cpu);
    init();
    atomic_store(&state->host_finished, 1);
    pthread_kill(cpu_thread, SIGUSR2);
    pthread_join(cpu_thread, NULL);
    printf("KVMEXITS,%llu,%llu\n", (unsigned long long)boot_exits, (unsigned long long)timed_exits);
#if KVM_STATS
    dump_kvm_stats(cpu_fd, "vcpu");
    dump_kvm_stats(vm_fd, "vm");
#endif
    return 0;
}
