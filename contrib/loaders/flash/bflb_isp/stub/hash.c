// SPDX-License-Identifier: GPL-2.0-or-later

#include "hash.h"

static const uint32_t sha256_k[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static const uint32_t sha256_h0[SHA256_STATE_WORDS] = {
	0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};

#define SHA256_SCHEDULE_WORDS	64
#define SHA256_LENGTH_BYTES	8

static uint32_t rotr(uint32_t x, unsigned int n)
{
	return (x >> n) | (x << (32 - n));
}

static uint32_t load_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void sha256_block(uint32_t state[SHA256_STATE_WORDS], const uint8_t block[SHA256_BLOCK_SIZE])
{
	uint32_t w[SHA256_SCHEDULE_WORDS];
	for (unsigned int i = 0; i < 16; i++)
		w[i] = load_be32(block + 4 * i);
	for (unsigned int i = 16; i < SHA256_SCHEDULE_WORDS; i++) {
		uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
	uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
	for (unsigned int i = 0; i < SHA256_SCHEDULE_WORDS; i++) {
		uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + sha256_k[i] + w[i];
		uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
		h = g;
		g = f;
		f = e;
		e = d + t1;
		d = c;
		c = b;
		b = a;
		a = t1 + t2;
	}
	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
	state[4] += e;
	state[5] += f;
	state[6] += g;
	state[7] += h;
}

void sha256_init(struct sha256 *h)
{
	for (unsigned int i = 0; i < SHA256_STATE_WORDS; i++)
		h->state[i] = sha256_h0[i];
	h->length = 0;
	h->used = 0;
}

void sha256_update(struct sha256 *h, const uint8_t *data, uint32_t len)
{
	h->length += len;
	while (len) {
		uint32_t n = SHA256_BLOCK_SIZE - h->used;
		if (n > len)
			n = len;
		for (uint32_t i = 0; i < n; i++)
			h->block[h->used + i] = data[i];
		h->used += n;
		data += n;
		len -= n;
		if (h->used == SHA256_BLOCK_SIZE) {
			sha256_block(h->state, h->block);
			h->used = 0;
		}
	}
}

void sha256_final(struct sha256 *h, uint8_t digest[SHA256_DIGEST_SIZE])
{
	uint32_t bits_hi = h->length >> 29;
	uint32_t bits_lo = h->length << 3;
	const uint8_t pad_start = 0x80;
	const uint8_t zero = 0;
	sha256_update(h, &pad_start, 1);
	while (h->used != SHA256_BLOCK_SIZE - SHA256_LENGTH_BYTES)
		sha256_update(h, &zero, 1);
	uint8_t len_be[SHA256_LENGTH_BYTES];
	for (unsigned int i = 0; i < 4; i++) {
		len_be[i] = (bits_hi >> (8 * (3 - i))) & 0xff;
		len_be[4 + i] = (bits_lo >> (8 * (3 - i))) & 0xff;
	}
	sha256_update(h, len_be, SHA256_LENGTH_BYTES);
	for (unsigned int i = 0; i < SHA256_STATE_WORDS; i++) {
		digest[4 * i] = h->state[i] >> 24;
		digest[4 * i + 1] = h->state[i] >> 16;
		digest[4 * i + 2] = h->state[i] >> 8;
		digest[4 * i + 3] = h->state[i];
	}
}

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
