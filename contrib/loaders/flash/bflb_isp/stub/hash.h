/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_STUB_HASH_H
#define BFLB_ISP_STUB_HASH_H

#include <stdint.h>

#define SHA256_BLOCK_SIZE	64
#define SHA256_DIGEST_SIZE	32
#define SHA256_STATE_WORDS	8

struct sha256 {
	uint32_t state[SHA256_STATE_WORDS];
	uint32_t length;
	uint8_t block[SHA256_BLOCK_SIZE];
	uint32_t used;
};

void sha256_init(struct sha256 *h);
void sha256_update(struct sha256 *h, const uint8_t *data, uint32_t len);
void sha256_final(struct sha256 *h, uint8_t digest[SHA256_DIGEST_SIZE]);

uint32_t crc32_ieee(const uint8_t *data, uint32_t len);

#endif
