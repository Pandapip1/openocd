// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * The "sim:bl702" serial port: a simulated BL702 (boot ROM, flash, eFuse, USB controller)
 * that runs the bflb_isp stub's own code, for the driver's tests.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <helper/log.h>
#include <helper/serial.h>

#include "bflb_isp.h"

#include "../../../contrib/loaders/flash/bflb_isp/stub/stub.c"
#include "../../../contrib/loaders/flash/bflb_isp/stub/hash.c"
#include "../../../contrib/loaders/flash/bflb_isp/stub/platform_bl702.c"
#include "../../../contrib/loaders/flash/bflb_isp/stub/usb_cdc.c"
#include "../../../contrib/loaders/flash/bflb_isp/stub/stub_runtime.c"
#include "../../../contrib/loaders/flash/bflb_isp/sim/bl702_sim.c"

static void sim_report(void *ctx, const char *msg)
{
	LOG_ERROR("%s", msg);
}

static void *sim_create(void)
{
	struct bl702_sim_config cfg;
	uint32_t len;
	const uint8_t *image = bflb_isp_stub(&len);
	bl702_sim_default_config(&cfg, image, len);
	cfg.report = sim_report;
	return bl702_sim_new(&cfg);
}

static void sim_destroy(void *dev)
{
	bl702_sim_free(dev);
}

static void sim_write(void *dev, const uint8_t *data, size_t len)
{
	bl702_sim_host_write(dev, data, len);
}

static size_t sim_read(void *dev, uint8_t *data, size_t cap)
{
	return bl702_sim_host_read(dev, data, cap);
}

static void sim_advance_ms(void *dev, unsigned int ms)
{
	bl702_sim_advance_ms(dev, ms);
}

static const struct serial_sim_model bl702_model = {
	.name = "bl702",
	.create = sim_create,
	.destroy = sim_destroy,
	.write = sim_write,
	.read = sim_read,
	.advance_ms = sim_advance_ms,
};

void bflb_isp_sim_register(void)
{
	serial_sim_register(&bl702_model);
}
