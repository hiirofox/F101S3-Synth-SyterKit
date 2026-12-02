/* SPDX-License-Identifier: GPL-2.0+ */
#include <asm/trap.h>

    .section .text.aw_f101_trap, "ax", @progbits
    .balign 64
    .globl aw_f101_trap_entry
    .hidden aw_f101_trap_entry
    .type aw_f101_trap_entry, @function
aw_f101_trap_entry:
    SAVE_ALL
    call aw_f101_handle_trap
    RESTORE_ALL
    .size aw_f101_trap_entry, . - aw_f101_trap_entry
