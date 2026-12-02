/* SPDX-License-Identifier: GPL-2.0-only */
/* Bare-metal QEMU setup for the shared ARMv7 cache and relocation code. */
    .syntax unified
    .arch armv7-a
    .arm
    .text
    .global _start
_start:
    cpsid if
    mov r0, #0
    mcr p15, 0, r0, c2, c0, 2       @ TTBCR: short descriptors, TTBR0 only
    mcr p15, 0, r0, c8, c7, 0       @ invalidate TLB
    mov r0, #1
    mcr p15, 0, r0, c3, c0, 0       @ domain 0 client
    ldr r0, =0x000a81a8
    mcr p15, 0, r0, c10, c2, 0      @ PRRR
    ldr r0, =0x40e040e0
    mcr p15, 0, r0, c10, c2, 1      @ NMRR
    ldr r0, =(OLD_TTBR | 0x59)
    mcr p15, 0, r0, c2, c0, 0
    dsb
    isb
    mrc p15, 0, r2, c1, c0, 0
    bic r2, r2, #0x20000000        @ AFE off
    bic r2, r2, #0x00080000        @ WXN off
    orr r2, r2, #0x10000000        @ TEX remap
    orr r2, r2, #0x1000            @ instruction cache
    orr r2, r2, #5                 @ data cache and MMU
    mcr p15, 0, r2, c1, c0, 0
    isb
    ldr r0, =CONTROL_PHYS
    ldr r1, =NEW_TTBR
    mrc p15, 0, r2, c1, c0, 0
    .global qemu_handoff_ready
qemu_handoff_ready:
    b pw3_cache_finish_and_enter
    .ltorg
    .section .note.GNU-stack,"",%progbits
