/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
/* Multiboot entry is used only by the TCG architectural IRQ self-test. */
.section .multiboot,"a"
.align 4
.long 0x1badb002
.long 0
.long -(0x1badb002)
.section .text.boot,"ax"
.code32
.global test_boot
test_boot:
    cli
    mov $0x1f0000, %esp
    /* The test ELF is linked at 1 MiB, leaving the production page tables
     * and journal at the same physical addresses as the KVM guest. */
    mov $0x2003, %eax
    mov %eax, 0x1000
    mov $0x2000, %edi
    mov $0x3003, %eax
    mov $4, %ecx
1:
    mov %eax, (%edi)
    add $0x1000, %eax
    add $8, %edi
    loop 1b
    mov $0x3000, %edi
    mov $0x83, %eax
    mov $2048, %ecx
2:
    mov %eax, (%edi)
    movl $0, 4(%edi)
    add $0x200000, %eax
    add $8, %edi
    loop 2b
    orl $0x18, 0x6fb8 /* PDE for 0xfee00000 */
    lgdt test_gdt_pointer
    mov %cr4, %eax
    or $0x20, %eax
    mov %eax, %cr4
    mov $0x1000, %eax
    mov %eax, %cr3
    mov $0xc0000080, %ecx
    rdmsr
    or $0x100, %eax
    wrmsr
    mov %cr0, %eax
    or $0x80000001, %eax
    mov %eax, %cr0
    ljmp $8, $test_long_mode
.code64
test_long_mode:
    mov $16, %eax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    mov $0x1f0000, %rsp
    jmp guest_entry
.align 8
test_gdt:
    .quad 0
    .quad 0x00af9b000000ffff
    .quad 0x00cf93000000ffff
test_gdt_pointer:
    .word 23
    .long test_gdt
.section .note.GNU-stack,"",@progbits
