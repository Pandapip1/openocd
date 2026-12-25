/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_STUB_H
#define BFLB_ISP_STUB_H

#include <stdbool.h>
#include <stdint.h>

#include "../bflb_isp_proto.h"

#define STUB_MAX_PAYLOAD	(8192 + BFLB_ISP_WORD_SIZE)
#define STUB_IO_CHUNK		1024

enum stub_result {
	STUB_OK,
	STUB_FAIL,
};

struct stub_platform {
	void *ctx;
	enum stub_result (*flash_set_para)(void *ctx, uint32_t pin_cfg, const uint8_t *sflash_cfg);
	enum stub_result (*flash_jedec_id)(void *ctx, uint8_t id[BFLB_ISP_JEDEC_ID_SIZE]);
	uint32_t (*flash_sector_size)(void *ctx);
	enum stub_result (*flash_erase_sector)(void *ctx, uint32_t addr);
	enum stub_result (*flash_chip_erase)(void *ctx);
	enum stub_result (*flash_program)(void *ctx, uint32_t addr, const uint8_t *data, uint32_t len);
	enum stub_result (*flash_read)(void *ctx, uint32_t addr, uint8_t *data, uint32_t len);
	enum stub_result (*flash_read_status)(void *ctx, uint8_t cmd, uint8_t *value, uint32_t len);
	enum stub_result (*flash_write_status)(void *ctx, uint8_t cmd, const uint8_t *value, uint32_t len);
	enum stub_result (*xip_enter)(void *ctx);
	enum stub_result (*xip_exit)(void *ctx);
	enum stub_result (*xip_read)(void *ctx, uint32_t addr, uint8_t *data, uint32_t len);
	enum stub_result (*read_mac)(void *ctx, uint8_t mac[BFLB_ISP_MAC_SIZE]);
	enum stub_result (*mem_read)(void *ctx, uint32_t addr, uint8_t *data, uint32_t len);
	void (*reset)(void *ctx);
	void (*send)(void *ctx, const uint8_t *data, uint32_t len);
};

enum stub_rx_state {
	STUB_RX_HANDSHAKE,
	STUB_RX_FRAME_START,
	STUB_RX_HEADER,
	STUB_RX_PAYLOAD,
	STUB_RX_DISCARD,
};

struct stub {
	const struct stub_platform *pf;
	enum stub_rx_state state;
	uint32_t sync_count;
	uint8_t header[BFLB_ISP_HDR_SIZE];
	uint32_t header_len;
	uint32_t payload_len;
	uint32_t payload_got;
	uint8_t payload[STUB_MAX_PAYLOAD];
	uint8_t io[STUB_IO_CHUNK];
	bool reset_requested;
};

void stub_init(struct stub *s, const struct stub_platform *pf);
void stub_feed(struct stub *s, const uint8_t *data, uint32_t len);

#endif
