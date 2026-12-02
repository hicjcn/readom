/* SPDX-License-Identifier: GPL-2.0-only */
/* ARM Linux EABI loader for the probe script. Its status is the syscall errno. */
    .syntax unified
    .arm
    .global _start
    .text
_start:
    ldr r3, [sp]
    cmp r3, #2
    beq unload
    cmp r3, #3
    bne usage
    ldr r3, [sp, #8]
    ldrb r3, [r3]
    cmp r3, #'l'
    bne usage

    ldr r0, [sp, #12]            @ path, already checked by the script
    mov r1, #0                   @ O_RDONLY
    mov r2, #0
    mov r7, #5                   @ open
    svc #0
    cmp r0, #0
    blt finish
    adr r1, no_params
    mov r2, #0                   @ enforce standard signature and ABI checks
    movw r7, #379                @ finit_module
    svc #0
    b finish

unload:
    ldr r3, [sp, #8]
    ldrb r3, [r3]
    cmp r3, #'u'
    bne usage
    adr r0, module_name
    mov r1, #2048                @ O_NONBLOCK, no forced removal
    mov r7, #129                 @ delete_module
    svc #0
finish:
    rsb r0, r0, #0
    b exit
usage:
    mov r0, #22                  @ EINVAL
exit:
    mov r7, #1                   @ exit
    svc #0
module_name:
    .asciz "readom_pw4_probe"
no_params:
    .byte 0
    .section .note.GNU-stack,"",%progbits
