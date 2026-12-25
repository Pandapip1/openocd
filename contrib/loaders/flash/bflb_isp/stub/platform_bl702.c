// SPDX-License-Identifier: GPL-2.0-or-later

#include "platform_bl702.h"

#define BL702_ERR_SUCCESS		0
#define FLASH_SET_PIN_MASK		0xffu
#define KIB				1024u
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

static const struct bl702_mem_window readable_ram[] = {
	{ BL702_ITCM_BASE, BL702_ITCM_SIZE },
	{ BL702_DTCM_BASE, BL702_DTCM_SIZE },
	{ BL702_OCRAM_BASE, BL702_OCRAM_SIZE },
};

typedef void (*rom_void_fn)(void);
typedef int (*rom_err_fn)(void);
typedef void (*rom_gpio_init_fn)(uint8_t pin_cfg, uint8_t restore_default);
typedef void (*rom_sflash_init_fn)(const struct bl702_sf_ctrl_cfg *cfg);
typedef void (*rom_jedec_fn)(struct bl702_sflash_cfg *cfg, uint8_t *data);
typedef int (*rom_sector_erase_fn)(struct bl702_sflash_cfg *cfg, uint32_t sector);
typedef int (*rom_chip_erase_fn)(struct bl702_sflash_cfg *cfg);
typedef int (*rom_program_fn)(struct bl702_sflash_cfg *cfg, uint8_t io, uint32_t addr, uint8_t *data, uint32_t len);
typedef int (*rom_read_fn)(struct bl702_sflash_cfg *cfg, uint8_t io, uint8_t cont, uint32_t addr, uint8_t *data,
	uint32_t len);
typedef int (*rom_reg_fn)(struct bl702_sflash_cfg *cfg, uint8_t cmd, uint8_t *value, uint8_t len);
typedef void (*rom_cfg_fn)(struct bl702_sflash_cfg *cfg);
typedef int (*rom_idbus_fn)(struct bl702_sflash_cfg *cfg, uint8_t io, uint8_t cont, uint32_t addr, uint32_t len);
typedef void (*rom_u32_fn)(uint32_t value);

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

static uint32_t sector_size(void *ctx)
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	return p->cfg.sector_size_kib * KIB;
}

static enum stub_result erase_sector(void *ctx, uint32_t addr)
{
	struct bl702_platform *p = ctx;
	uint32_t size = sector_size(p);
	return rom_result(ROM(rom_sector_erase_fn, BL702_ROM_SFLASH_SECTOR_ERASE)(&p->cfg, addr / size));
}

static enum stub_result chip_erase(void *ctx)
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	return rom_result(ROM(rom_chip_erase_fn, BL702_ROM_SFLASH_CHIP_ERASE)(&p->cfg));
}

static enum stub_result program(void *ctx, uint32_t addr, const uint8_t *data, uint32_t len)
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	return rom_result(ROM(rom_program_fn, BL702_ROM_SFLASH_PROGRAM)(&p->cfg, p->cfg.io_mode, addr,
		(uint8_t *)data, len));
}

static enum stub_result flash_read(void *ctx, uint32_t addr, uint8_t *data, uint32_t len)
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	return rom_result(ROM(rom_read_fn, BL702_ROM_SFLASH_READ)(&p->cfg, p->cfg.io_mode, 0, addr, data, len));
}

static enum stub_result read_status(void *ctx, uint8_t cmd, uint8_t *value, uint32_t len)
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	return rom_result(ROM(rom_reg_fn, BL702_ROM_SFLASH_READ_REG_WITH_CMD)(&p->cfg, cmd, value, len));
}

static enum stub_result write_status(void *ctx, uint8_t cmd, const uint8_t *value, uint32_t len)
{
	struct bl702_platform *p = ctx;
	uint8_t buf[BFLB_ISP_STATUS_REG_MAX_LEN];
	for (uint32_t i = 0; i < len; i++)
		buf[i] = value[i];
	ensure_flash(p);
	return rom_result(ROM(rom_reg_fn, BL702_ROM_SFLASH_WRITE_REG_WITH_CMD)(&p->cfg, cmd, buf, len));
}

static enum stub_result xip_enter(void *ctx)
{
	struct bl702_platform *p = ctx;
	ensure_flash(p);
	ROM(rom_cfg_fn, BL702_ROM_SFLASH_SET_BURST_WRAP)(&p->cfg);
	ROM(rom_u32_fn, BL702_ROM_SF_CTRL_SET_FLASH_IMAGE_OFFSET)(0);
	int err = ROM(rom_idbus_fn, BL702_ROM_SFLASH_SET_IDBUS_CFG)(&p->cfg, p->cfg.io_mode, p->cfg.c_read_support, 0,
		BL702_FLASH_MAX_SIZE);
	p->xip = err == BL702_ERR_SUCCESS;
	return rom_result(err);
}

static enum stub_result xip_exit(void *ctx)
{
	struct bl702_platform *p = ctx;
	ROM(rom_u32_fn, BL702_ROM_SF_CTRL_SET_OWNER)(BL702_SF_CTRL_OWNER_SAHB);
	ROM(rom_cfg_fn, BL702_ROM_SFLASH_RESET_CONTINUE_READ)(&p->cfg);
	ROM(rom_cfg_fn, BL702_ROM_SFLASH_DISABLE_BURST_WRAP)(&p->cfg);
	p->xip = false;
	return STUB_OK;
}

static enum stub_result xip_read(void *ctx, uint32_t addr, uint8_t *data, uint32_t len)
{
	struct bl702_platform *p = ctx;
	if (!p->xip || addr >= BL702_FLASH_MAX_SIZE || len > BL702_FLASH_MAX_SIZE - addr)
		return STUB_FAIL;
	for (uint32_t i = 0; i < len; i++)
		data[i] = hal_read8(BL702_XIP_BASE + addr + i);
	return STUB_OK;
}

static uint32_t zero_bits(uint8_t b)
{
	uint32_t n = 0;
	for (unsigned int i = 0; i < 8; i++)
		n += !((b >> i) & 1);
	return n;
}

static enum stub_result read_mac(void *ctx, uint8_t mac[BFLB_ISP_MAC_SIZE])
{
	ROM(rom_void_fn, BL702_ROM_EF_CTRL_LOAD_EFUSE_R0)();
	bflb_isp_put_u32(mac, hal_read32(BL702_EF_DATA_0_WIFI_MAC_LOW));
	bflb_isp_put_u32(mac + BFLB_ISP_WORD_SIZE, hal_read32(BL702_EF_DATA_0_WIFI_MAC_HIGH));
	uint32_t parity = hal_read32(BL702_EF_DATA_0_KEY_SLOT_5_W2) & BL702_EF_MAC_PARITY_MASK;
	uint32_t zeros = 0;
	for (unsigned int i = 0; i < BFLB_ISP_MAC_SIZE; i++)
		zeros += zero_bits(mac[i]);
	return (zeros & BL702_EF_MAC_PARITY_MASK) == parity ? STUB_OK : STUB_FAIL;
}

static bool in_readable_ram(uint32_t addr, uint32_t len)
{
	for (unsigned int i = 0; i < sizeof(readable_ram) / sizeof(readable_ram[0]); i++) {
		const struct bl702_mem_window *w = &readable_ram[i];
		if (addr >= w->base && addr - w->base <= w->size && len <= w->size - (addr - w->base))
			return true;
	}
	return false;
}

static enum stub_result mem_read(void *ctx, uint32_t addr, uint8_t *data, uint32_t len)
{
	if (!in_readable_ram(addr, len))
		return STUB_FAIL;
	for (uint32_t i = 0; i < len; i++)
		data[i] = hal_read8(addr + i);
	return STUB_OK;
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
	p->xip = false;
	p->cfg = default_sflash_cfg;
	*pf = (struct stub_platform) {
		.ctx = p,
		.flash_set_para = set_para,
		.flash_jedec_id = jedec_id,
		.flash_sector_size = sector_size,
		.flash_erase_sector = erase_sector,
		.flash_chip_erase = chip_erase,
		.flash_program = program,
		.flash_read = flash_read,
		.flash_read_status = read_status,
		.flash_write_status = write_status,
		.xip_enter = xip_enter,
		.xip_exit = xip_exit,
		.xip_read = xip_read,
		.read_mac = read_mac,
		.mem_read = mem_read,
		.reset = reset,
		.send = forward_send,
	};
	p->send = send;
	p->send_ctx = send_ctx;
}
