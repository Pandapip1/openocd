// SPDX-License-Identifier: GPL-2.0-or-later

#include "hash.h"

#define CRC32_IEEE_REFLECTED_POLY	0xedb88320u

uint32_t crc32_ieee(const uint8_t *data, uint32_t len)
{
	uint32_t crc = 0xffffffffu;
	for (uint32_t i = 0; i < len; i++) {
		crc ^= data[i];
		for (unsigned int b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (CRC32_IEEE_REFLECTED_POLY & -(crc & 1));
	}
	return ~crc;
}
