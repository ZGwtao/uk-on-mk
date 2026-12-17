/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
.section .text.entry,"ax"
.global guest_entry
guest_entry:
    cld
    call guest_main
    ud2

.text
.global irq_entry
irq_entry:
    push %rax
    push %rbx
    push %rcx
    push %rdx
    push %rsi
    push %rdi
    push %rbp
    push %r8
    push %r9
    push %r10
    push %r11
    push %r12
    push %r13
    push %r14
    push %r15
    mov %rsp, %rbx
    and $-16, %rsp
    cld
    call guest_irq
    mov %rbx, %rsp
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r11
    pop %r10
    pop %r9
    pop %r8
    pop %rbp
    pop %rdi
    pop %rsi
    pop %rdx
    pop %rcx
    pop %rbx
    pop %rax
    iretq

.global fatal_entry
fatal_entry:
    cli
    and $-16, %rsp
    call guest_fatal
    ud2
.section .note.GNU-stack,"",@progbits
