/* SPDX-License-Identifier: GPL-2.0-or-later */

ENTRY(_start)

MEMORY
{
	itcm (rx) : ORIGIN = 0x22010000, LENGTH = 32K
	dtcm (rw) : ORIGIN = 0x42018000, LENGTH = 32K
}

SECTIONS
{
	.text : {
		KEEP(*(.text.start))
		*(.text .text.*)
		*(.rodata .rodata.*)
		*(.srodata .srodata.*)
		. = ALIGN(4);
	} > itcm

	.bss (NOLOAD) : {
		. = ALIGN(4);
		__bss_start = .;
		*(.sbss .sbss.* .bss .bss.* COMMON)
		. = ALIGN(4);
		__bss_end = .;
	} > dtcm

	.stack (NOLOAD) : {
		. = ALIGN(16);
		. += 4K;
		__stack_top = .;
	} > dtcm

	.data : {
		*(.data .data.* .sdata .sdata.*)
	} > dtcm

	/DISCARD/ : { *(.comment .riscv.attributes) }
}

ASSERT(SIZEOF(.data) == 0, "the stub has no initialised writable data: the image only loads .text")
ASSERT(SIZEOF(.text) <= LENGTH(itcm), "stub code does not fit ITCM")
