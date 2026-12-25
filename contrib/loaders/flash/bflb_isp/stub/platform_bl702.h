/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_PLATFORM_BL702_H
#define BFLB_ISP_PLATFORM_BL702_H

#include <stdbool.h>

#include "bl702.h"
#include "stub.h"

struct bl702_platform {
	struct bl702_sflash_cfg cfg;
	bool flash_ready;
	bool xip;
	void *send_ctx;
	void (*send)(void *ctx, const uint8_t *data, uint32_t len);
};

void platform_bl702_init(struct bl702_platform *p, struct stub_platform *pf, void *send_ctx,
	void (*send)(void *ctx, const uint8_t *data, uint32_t len));

#endif
