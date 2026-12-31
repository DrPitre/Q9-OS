.syntax unified
.arm
.section .text.entry,"ax"
.global mod_entry
.type mod_entry,%function
mod_entry:
    b q9_zero_platform_start
