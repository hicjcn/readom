/* SPDX-License-Identifier: GPL-2.0-only */
/* ARM EABI PID 1. Report over the already-open console and wait for reset. */
    .syntax unified
    .arm
    .global _start
    .text
_start:
    mov r0, #1
    adr r1, message
    mov r2, #message_end-message
    mov r7, #4                  @ write
    svc #0
#ifdef PW4_FRONTLIGHT
    bl pw4_frontlight_signal
#endif
1:
    mov r7, #29                 @ pause
    svc #0
    b 1b
message:
    .ascii "READOM PW4 RAM INIT READY\n"
message_end:
    .section .note.GNU-stack,"",%progbits
