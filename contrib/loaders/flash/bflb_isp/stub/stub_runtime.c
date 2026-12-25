// SPDX-License-Identifier: GPL-2.0-or-later

#include "stub_runtime.h"

static void usb_send(void *ctx, const uint8_t *data, uint32_t len)
{
	usb_cdc_write(ctx, data, len);
}

void stub_runtime_init(struct stub_runtime *rt)
{
	usb_cdc_init(&rt->usb);
	platform_bl702_init(&rt->platform, &rt->stub_platform, &rt->usb, usb_send);
	stub_init(&rt->stub, &rt->stub_platform);
}

void stub_runtime_step(struct stub_runtime *rt)
{
	uint8_t rx[USB_FS_MAX_PACKET];
	usb_cdc_service(&rt->usb);
	uint32_t n = usb_cdc_read(&rt->usb, rx, sizeof(rx));
	if (n)
		stub_feed(&rt->stub, rx, n);
}
