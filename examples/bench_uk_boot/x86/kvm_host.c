/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
/* Reuse the already validated ELF/multiboot/KVM boot adapter, not its workload. */
#if BOOT_ANALYSIS
#include <stddef.h>
static void prepare_boot_ram(void *memory, size_t length);
#endif
#define main delivery_host_main
#include "../../bench_uk_delivery/x86/host.c"
#undef main
#include "../boot.h"
#if BOOT_ANALYSIS
#include <sys/resource.h>
static const char *ram_mode = "normal";
static uint64_t preparation_ns;

static void prepare_boot_ram(void *memory, size_t length)
{
    uint64_t before = wall_ns();
    if (!strcmp(ram_mode, "nohuge")) {
        if (madvise(memory, length, MADV_NOHUGEPAGE)) {
            fail("boot MADV_NOHUGEPAGE");
        }
    } else if (!strcmp(ram_mode, "prefault")) {
        for (size_t offset = 0; offset < length; offset += 4096) {
            *((volatile unsigned char *)memory + offset) = 0;
        }
    }

    preparation_ns = wall_ns() - before;
}

static void dump_stats(int fd, unsigned sample, const char *scope)
{
    int stats = ioctl(fd, KVM_GET_STATS_FD, 0);
    if (stats < 0) {
        fail("KVM_GET_STATS_FD");
    }

    struct kvm_stats_header header;
    if (pread(stats, &header, sizeof(header), 0) != sizeof(header)) {
        fail("KVM stats header");
    }

    size_t descriptor_size = sizeof(struct kvm_stats_desc) + header.name_size;
    struct kvm_stats_desc *descriptor = malloc(descriptor_size);
    if (!descriptor) {
        fail("KVM stats allocation");
    }

    for (unsigned index = 0; index < header.num_desc; index++) {
        off_t offset = header.desc_offset + index * descriptor_size;
        if (pread(stats, descriptor, descriptor_size, offset) != (ssize_t)descriptor_size) {
            fail("KVM stats descriptor");
        }

        for (unsigned bucket = 0; bucket < descriptor->size; bucket++) {
            uint64_t value;
            offset = header.data_offset + descriptor->offset + bucket * sizeof(value);
            if (pread(stats, &value, sizeof(value), offset) != sizeof(value)) {
                fail("KVM stats value");
            }

            printf("KVMSTAT,%u,%s,%.*s,%u,%llu\n", sample, scope, header.name_size, descriptor->name, bucket,
                   (unsigned long long)value);
        }
    }

    free(descriptor);
    close(stats);
}
#endif
void init(void)
{
}

int main(int argc, char **argv)
{
#if BOOT_ANALYSIS
    if (argc != 5) {
        fprintf(stderr, "Usage: %s receiver.elf CPU COUNT normal|nohuge|prefault\n", argv[0]);
        return 2;
    }

    ram_mode = argv[4];
    bool supported = !strcmp(ram_mode, "normal") || !strcmp(ram_mode, "nohuge") || !strcmp(ram_mode, "prefault");
    if (!supported) {
        return 2;
    }
#else
    if (argc != 4) {
        fprintf(stderr, "Usage: %s receiver.elf CPU COUNT\n", argv[0]);
        return 2;
    }
#endif
    unsigned count = strtoul(argv[3], NULL, 0);
    receiver_cpu = strtoul(argv[2], NULL, 0);
    pin(receiver_cpu);
    setvbuf(stdout, NULL, _IONBF, 0);
    void *mapping = mmap((void *)SHARED_ADDRESS, 0x200000, PROT_READ | PROT_WRITE,
                         MAP_SHARED | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (mapping == MAP_FAILED) {
        fail("boot journal");
    }
    journal_ready = true;
    uint64_t hz = measure_tsc();
    atomic_store(&state->clock_hz, hz);
    printf("BOOTMETA,kvm,%llu,%u\n", (unsigned long long)hz, count);
    for (unsigned i = 0; i < count; i++) {
        memset(mapping, 0, sizeof(struct boot_record));
#if BOOT_ANALYSIS
        memset((char *)mapping + 256, 0, sizeof(struct boot_profile));
        uint64_t setup_start = wall_ns();
#endif
        setup(argv[1]);
#if BOOT_ANALYSIS
        uint64_t setup_ns = wall_ns() - setup_start;
        struct rusage before, after;
        if (getrusage(RUSAGE_THREAD, &before)) {
            fail("boot getrusage before");
        }

        uint64_t userspace_ns = 0;
        unsigned io_count = 0;
        struct {
            unsigned count;
            uint64_t ns;
        } ports[2][256] = { 0 };
#endif
        uint64_t start = wall_ns();
        bool finished = false;
        while (!finished) {
            if (ioctl(cpu_fd, KVM_RUN, 0) < 0) {
                fail("boot KVM_RUN");
            }
            if (run->exit_reason != KVM_EXIT_IO) {
                fail("unexpected boot exit");
            }
            unsigned char *data = (unsigned char *)run + run->io.data_offset;
#if BOOT_ANALYSIS
            uint64_t emulation_start = wall_ns();
            io_count++;
#endif
            if (run->io.direction == KVM_EXIT_IO_OUT) {
                if (run->io.port == 0xf4) {
                    finished = true;
                } else if (run->io.port == 0x70) {
                    rtc_register = data[0];
                }
            } else {
                memset(data, 0xff, run->io.size * run->io.count);
                if (run->io.port == 0x71) {
                    data[0] = rtc_value();
                }
            }
#if BOOT_ANALYSIS
            uint64_t elapsed = wall_ns() - emulation_start;
            userspace_ns += elapsed;
            if (run->io.port < 256) {
                unsigned direction = run->io.direction == KVM_EXIT_IO_OUT;
                ports[direction][run->io.port].count++;
                ports[direction][run->io.port].ns += elapsed;
            }
#endif
        }
        uint64_t external = wall_ns() - start;
#if BOOT_ANALYSIS
        if (getrusage(RUSAGE_THREAD, &after)) {
            fail("boot getrusage after");
        }
#endif
        struct boot_record *record = mapping;
        if (!boot_record_valid(record)) {
            fail("boot application validation");
        }
        printf("BOOT,kvm,%u,%llu,%llu,%llu,%llu,%llu\n", i + 1, (unsigned long long)(record->end - record->start),
               (unsigned long long)hz, (unsigned long long)record->start, (unsigned long long)record->end,
               (unsigned long long)external);
#if BOOT_ANALYSIS
        printf("BOOTHOST,%u,%llu,%llu,%u,%llu\n", i + 1, (unsigned long long)setup_ns,
               (unsigned long long)preparation_ns, io_count, (unsigned long long)userspace_ns);
        printf("BOOTRESOURCE,%u,%ld,%ld,%ld,%ld\n", i + 1, after.ru_minflt - before.ru_minflt,
               after.ru_majflt - before.ru_majflt, after.ru_nvcsw - before.ru_nvcsw,
               after.ru_nivcsw - before.ru_nivcsw);
        struct boot_profile *profile = (void *)((char *)mapping + 256);
        if (profile->magic == BOOT_PROFILE_MAGIC) {
            if (profile->count > BOOT_PROFILE_MARKS) {
                fail("boot profile count");
            }

            for (unsigned mark = 0; mark < profile->count; mark++) {
                printf("BOOTPHASE,%u,%llu,%llu\n", i + 1, (unsigned long long)profile->marks[mark].phase,
                       (unsigned long long)profile->marks[mark].ticks);
            }
        }

        for (unsigned direction = 0; direction < 2; direction++) {
            for (unsigned port = 0; port < 256; port++) {
                if (ports[direction][port].count) {
                    printf("BOOTIO,%u,%u,%u,%u,%llu\n", i + 1, direction, port, ports[direction][port].count,
                           (unsigned long long)ports[direction][port].ns);
                }
            }
        }

        dump_stats(cpu_fd, i + 1, "vcpu");
        dump_stats(vm_fd, i + 1, "vm");
#endif
        int run_size = ioctl(system_fd, KVM_GET_VCPU_MMAP_SIZE, 0);
        munmap(run, run_size);
        close(cpu_fd);
        close(vm_fd);
        close(system_fd);
        munmap(ram, RAM_SIZE);
    }
    puts("BOOT|PASS: fresh images reached main and allocator/RAMFS checks passed");
    return 0;
}
