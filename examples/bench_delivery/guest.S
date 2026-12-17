/* Copyright 2026, UNSW
 * SPDX-License-Identifier: BSD-2-Clause */
.section .text.start, "ax"
.global _start
_start:
    ldr x0, =guest_stack_top
    mov sp, x0
    ldr x0, =__bss_start
    ldr x1, =__bss_end
1:
    cmp x0, x1
    b.hs 2f
    str xzr, [x0], #8
    b 1b
2:
    bl guest_main
    b .

.balign 2048
.global guest_vectors
guest_vectors:
.macro VECTOR destination
    b \destination
    .balign 128
.endm
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR irq_entry
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
    VECTOR guest_bad_exception
irq_entry:
    sub sp, sp, #256
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x19, [sp, #144]
    stp x20, x21, [sp, #160]
    stp x22, x23, [sp, #176]
    stp x24, x25, [sp, #192]
    stp x26, x27, [sp, #208]
    stp x28, x29, [sp, #224]
    str x30, [sp, #240]
    bl guest_irq
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x19, [sp, #144]
    ldp x20, x21, [sp, #160]
    ldp x22, x23, [sp, #176]
    ldp x24, x25, [sp, #192]
    ldp x26, x27, [sp, #208]
    ldp x28, x29, [sp, #224]
    ldr x30, [sp, #240]
    add sp, sp, #256
    eret

.section .bss, "aw", %nobits
.balign 16
    .skip 16384
guest_stack_top:
