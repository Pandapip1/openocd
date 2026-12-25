/* SPDX-License-Identifier: GPL-2.0-or-later */

#define MSTATUS_MIE	0x8

	.section .text.start
	.global _start
_start:
	csrci	mstatus, MSTATUS_MIE
	la	sp, __stack_top
	la	a0, __bss_start
	la	a1, __bss_end
1:
	bgeu	a0, a1, 2f
	sw	zero, 0(a0)
	addi	a0, a0, 4
	j	1b
2:
	call	stub_main
3:
	j	3b
