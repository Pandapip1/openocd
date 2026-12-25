# SPDX-License-Identifier: GPL-2.0-or-later

BIN2C = ../../../../../src/helper/bin2char.sh

CROSS_COMPILE ?= riscv64-unknown-elf-

CC = $(CROSS_COMPILE)gcc
OBJCOPY = $(CROSS_COMPILE)objcopy
OBJDUMP = $(CROSS_COMPILE)objdump
PYTHON ?= python3

CFLAGS = -march=rv32imac_zicsr -mabi=ilp32 -std=c11 -Os -g -ffreestanding -fno-builtin \
	-fno-tree-loop-distribute-patterns -msmall-data-limit=0 -nostdlib -nostartfiles -static \
	-Wall -Wextra -Wno-unused-parameter -Werror

SRCS = start.S target_main.c stub_runtime.c stub.c hash.c platform_bl702.c usb_cdc.c mem.c

all: bflb_isp_stub.inc

.PHONY: all clean check

bflb_isp_stub.elf: $(SRCS) stub.ld *.h ../bflb_isp_proto.h
	$(CC) $(CFLAGS) -T stub.ld $(SRCS) -o $@

bflb_isp_stub.lst: bflb_isp_stub.elf
	$(OBJDUMP) -d $< > $@

check: bflb_isp_stub.lst
	$(PYTHON) check_image.py $<

bflb_isp_stub.bin: bflb_isp_stub.elf check
	$(OBJCOPY) -O binary -j .text $< $@

bflb_isp_stub.inc: bflb_isp_stub.bin
	$(BIN2C) < $< > $@

clean:
	-rm -f *.elf *.lst *.bin
