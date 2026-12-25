/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_BL702_SIM_H
#define BFLB_ISP_BL702_SIM_H

#include <stdbool.h>
#include <stdint.h>

#include "../bflb_isp_proto.h"

struct bl702_sim;

struct bl702_sim_config {
	uint32_t flash_size;
	uint8_t jedec_id[BFLB_ISP_JEDEC_ID_SIZE];
	uint8_t mac[BFLB_ISP_MAC_SIZE];
	bool host_sends_zlp;
	const uint8_t *stub_image;
	uint32_t stub_image_len;
	void *report_ctx;
	void (*report)(void *ctx, const char *msg);
};

void bl702_sim_default_config(struct bl702_sim_config *cfg, const uint8_t *stub_image, uint32_t stub_image_len);
struct bl702_sim *bl702_sim_new(const struct bl702_sim_config *cfg);
void bl702_sim_free(struct bl702_sim *sim);
void bl702_sim_host_write(struct bl702_sim *sim, const uint8_t *data, uint32_t len);
uint32_t bl702_sim_host_read(struct bl702_sim *sim, uint8_t *data, uint32_t cap);
void bl702_sim_advance_ms(struct bl702_sim *sim, uint32_t ms);
bool bl702_sim_halted(const struct bl702_sim *sim);
bool bl702_sim_flash_peek(const struct bl702_sim *sim, uint32_t addr, uint8_t *data, uint32_t len);
uint8_t bl702_sim_initial_flash_byte(uint32_t addr);

#endif
