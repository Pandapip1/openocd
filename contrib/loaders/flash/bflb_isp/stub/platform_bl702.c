// SPDX-License-Identifier: GPL-2.0-or-later

#include "platform_bl702.h"

#define BL702_ERR_SUCCESS		0
#define FLASH_SET_PIN_MASK		0xffu
#define GPIO_RESTORE_DEFAULT		1

#define DEFAULT_JEDEC_ID_CMD		0x9f
#define DEFAULT_SECTOR_SIZE_KIB		4
#define DEFAULT_PAGE_SIZE		256
#define DEFAULT_CHIP_ERASE_CMD		0xc7
#define DEFAULT_SECTOR_ERASE_CMD	0x20
#define DEFAULT_WRITE_ENABLE_CMD	0x06
#define DEFAULT_PAGE_PROGRAM_CMD	0x02
#define DEFAULT_READ_CMD		0x03
#define DEFAULT_READ_STATUS_REG1_CMD	0x05
#define DEFAULT_READ_STATUS_REG2_CMD	0x35
#define DEFAULT_WRITE_STATUS_REG1_CMD	0x01
#define DEFAULT_WRITE_STATUS_REG2_CMD	0x31
#define DEFAULT_WEL_BIT			1
#define DEFAULT_BUSY_BIT		0
#define DEFAULT_REG_LEN			1
#define DEFAULT_SECTOR_ERASE_TIME_MS	1000
#define DEFAULT_PAGE_PROGRAM_TIME	200
#define DEFAULT_CHIP_ERASE_TIME_MS	UINT16_MAX

static const struct bl702_sflash_cfg default_sflash_cfg = {
	.io_mode = BL702_SF_CTRL_NIO_MODE,
	.jedec_id_cmd = DEFAULT_JEDEC_ID_CMD,
	.sector_size_kib = DEFAULT_SECTOR_SIZE_KIB,
	.page_size = DEFAULT_PAGE_SIZE,
	.chip_erase_cmd = DEFAULT_CHIP_ERASE_CMD,
	.sector_erase_cmd = DEFAULT_SECTOR_ERASE_CMD,
	.write_enable_cmd = DEFAULT_WRITE_ENABLE_CMD,
	.page_program_cmd = DEFAULT_PAGE_PROGRAM_CMD,
	.fast_read_cmd = DEFAULT_READ_CMD,
	.wr_enable_bit = DEFAULT_WEL_BIT,
	.busy_bit = DEFAULT_BUSY_BIT,
	.wr_enable_read_reg_len = DEFAULT_REG_LEN,
	.busy_read_reg_len = DEFAULT_REG_LEN,
	.read_reg_cmd = { DEFAULT_READ_STATUS_REG1_CMD, DEFAULT_READ_STATUS_REG2_CMD },
	.write_reg_cmd = { DEFAULT_WRITE_STATUS_REG1_CMD, DEFAULT_WRITE_STATUS_REG2_CMD },
	.time_e_sector_ms = DEFAULT_SECTOR_ERASE_TIME_MS,
	.time_page_pgm_us = DEFAULT_PAGE_PROGRAM_TIME,
	.time_ce_ms = DEFAULT_CHIP_ERASE_TIME_MS,
};

static const struct bl702_sf_ctrl_cfg sf_ctrl_cfg = {
	.owner = BL702_SF_CTRL_OWNER_SAHB,
	.clk_invert = 1,
	.rx_clk_invert = 1,
};

typedef int (*rom_err_fn)(void);
typedef void (*rom_gpio_init_fn)(uint8_t pin_cfg, uint8_t restore_default);
typedef void (*rom_sflash_init_fn)(const struct bl702_sf_ctrl_cfg *cfg);
typedef void (*rom_jedec_fn)(struct bl702_sflash_cfg *cfg, uint8_t *data);
typedef int (*rom_read_fn)(struct bl702_sflash_cfg *cfg, uint8_t io, uint8_t cont, uint32_t addr, uint8_t *data,
	uint32_t len);

#define ROM(type, slot) ({ uintptr_t rom_fn_addr = hal_rom_api(slot); (type)rom_fn_addr; })

static enum stub_result rom_result(int err)
{
	return err == BL702_ERR_SUCCESS ? STUB_OK : STUB_FAIL;
}

static uint8_t flash_pin_cfg_from_efuse(void)
{
	uint32_t dev_info = hal_read32(BL702_EF_DATA_0_KEY_SLOT_5_W2);
	uint32_t flash_cfg = (dev_info >> BL702_DEV_INFO_FLASH_CFG_POS) & BL702_DEV_INFO_FLASH_CFG_MASK;
	uint32_t swap_cfg = (dev_info >> BL702_DEV_INFO_SF_SWAP_CFG_POS) & BL702_DEV_INFO_SF_SWAP_CFG_MASK;
	return (flash_cfg << BL702_FLASH_PIN_CFG_FLASH_CFG_SHIFT) | swap_cfg;
}

static enum stub_result set_para(void *ctx, uint32_t flash_set, const uint8_t *sflash_cfg)
{
	struct bl702_platform *p = ctx;
	uint8_t pin = flash_set & FLASH_SET_PIN_MASK;
	if (pin >= BFLB_ISP_FLASH_PIN_FROM_EFUSE)
		pin = flash_pin_cfg_from_efuse();
	ROM(rom_gpio_init_fn, BL702_ROM_SF_CFG_INIT_FLASH_GPIO)(pin, GPIO_RESTORE_DEFAULT);
	ROM(rom_sflash_init_fn, BL702_ROM_SFLASH_INIT)(&sf_ctrl_cfg);
	p->cfg = default_sflash_cfg;
	if (sflash_cfg) {
		uint8_t *dst = (uint8_t *)&p->cfg;
		for (uint32_t i = 0; i < sizeof(p->cfg); i++)
			dst[i] = sflash_cfg[i];
	}
	p->flash_ready = true;
	return STUB_OK;
}

static void ensure_flash(struct bl702_platform *p)
{
	if (!p->flash_ready)
		set_para(p, BFLB_ISP_FLASH_PIN_FROM_EFUSE, 0);
}

static enum stub_result jedec_id(void *ctx, uint8_t id[BFLB_ISP_JEDEC_ID_SIZE])
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	ROM(rom_jedec_fn, BL702_ROM_SFLASH_GET_JEDEC_ID)(&p->cfg, id);
	return STUB_OK;
}

static enum stub_result flash_read(void *ctx, uint32_t addr, uint8_t *data, uint32_t len)
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	return rom_result(ROM(rom_read_fn, BL702_ROM_SFLASH_READ)(&p->cfg, p->cfg.io_mode, 0, addr, data, len));
}

static void forward_send(void *ctx, const uint8_t *data, uint32_t len)
{
	struct bl702_platform *p = ctx;
	p->send(p->send_ctx, data, len);
}

static void reset(void *ctx)
{
	ROM(rom_err_fn, BL702_ROM_GLB_SW_SYSTEM_RESET)();
}

void platform_bl702_init(struct bl702_platform *p, struct stub_platform *pf, void *send_ctx,
	void (*send)(void *ctx, const uint8_t *data, uint32_t len))
{
	p->flash_ready = false;
	p->cfg = default_sflash_cfg;
	*pf = (struct stub_platform) {
		.ctx = p,
		.flash_set_para = set_para,
		.flash_jedec_id = jedec_id,
		.flash_read = flash_read,
		.reset = reset,
		.send = forward_send,
	};
	p->send = send;
	p->send_ctx = send_ctx;
}
