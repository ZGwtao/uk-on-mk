/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
#pragma once

static void read_kvm_stat(int fd, void *data, size_t size, off_t offset)
{
    ssize_t count = pread(fd, data, size, offset);
    if (count != (ssize_t)size) {
        fail("KVM statistics read");
    }
}

/* Diagnostic build only: read cumulative counters after all timed work and
 * vCPU thread completion. Formal runs use the original launcher binary. */
static void dump_kvm_stats(int owner, const char *scope)
{
    int fd = ioctl(owner, KVM_GET_STATS_FD, 0);
    if (fd < 0) {
        fail("KVM_GET_STATS_FD");
    }
    struct kvm_stats_header header;
    read_kvm_stat(fd, &header, sizeof(header), 0);
    if (header.name_size > 256 || header.num_desc > 4096) {
        fail("KVM statistics header");
    }
    size_t stride = sizeof(struct kvm_stats_desc) + header.name_size;
    struct kvm_stats_desc *descriptor = calloc(1, stride + 1);
    if (!descriptor) {
        fail("KVM statistics descriptor allocation");
    }
    for (unsigned i = 0; i < header.num_desc; i++) {
        read_kvm_stat(fd, descriptor, stride, header.desc_offset + i * stride);
        if (descriptor->size != 1) {
            continue;
        }
        uint64_t value;
        read_kvm_stat(fd, &value, sizeof(value), header.data_offset + descriptor->offset);
        printf("KVMSTAT,%s,%s,%llu,%d,%u\n", scope, descriptor->name, (unsigned long long)value, descriptor->exponent,
               descriptor->flags);
    }
    free(descriptor);
    close(fd);
}
