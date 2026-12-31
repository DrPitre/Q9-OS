.syntax unified
.arm
.section .text.zero_platform_call,"ax"
.global zero_platform_call
.type zero_platform_call,%function
/* r0 is the private PIC base, r1 is the entry, r2 is the callback argument. */
zero_platform_call:
    push {r9, lr}
    mov r9, r0
    mov r0, r2
    blx r1
    pop {r9, pc}
