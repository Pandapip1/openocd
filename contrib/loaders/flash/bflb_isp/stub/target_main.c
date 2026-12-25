// SPDX-License-Identifier: GPL-2.0-or-later

#include "bl702.h"
#include "stub_runtime.h"

__attribute__((noinline)) uint32_t hal_read32(uint32_t addr)
{
	return *(volatile uint32_t *)(uintptr_t)addr;
}

__attribute__((noinline)) void hal_write32(uint32_t addr, uint32_t value)
{
	*(volatile uint32_t *)(uintptr_t)addr = value;
}

__attribute__((noinline)) uint8_t hal_read8(uint32_t addr)
{
	return *(volatile uint8_t *)(uintptr_t)addr;
}

__attribute__((noinline)) uintptr_t hal_rom_api(unsigned int slot)
{
	return ((const uintptr_t *)(uintptr_t)BL702_ROM_APITABLE)[slot];
}

static struct stub_runtime runtime;

void stub_main(void)
{
	stub_runtime_init(&runtime);
	for (;;)
		stub_runtime_step(&runtime);
}
