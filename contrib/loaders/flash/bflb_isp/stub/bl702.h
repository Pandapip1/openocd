/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_BL702_H
#define BFLB_ISP_BL702_H

#include <stddef.h>
#include <stdint.h>

#include "../bflb_isp_proto.h"

uint32_t hal_read32(uint32_t addr);
void hal_write32(uint32_t addr, uint32_t value);
uint8_t hal_read8(uint32_t addr);
uintptr_t hal_rom_api(unsigned int slot);

#define BL702_ROM_APITABLE		0x21018800u

enum bl702_rom_api_slot {
	BL702_ROM_GLB_SW_SYSTEM_RESET = 34,
	BL702_ROM_EF_CTRL_LOAD_EFUSE_R0 = 51,
	BL702_ROM_SFLASH_INIT = 88,
	BL702_ROM_SFLASH_READ_REG_WITH_CMD = 92,
	BL702_ROM_SFLASH_WRITE_REG_WITH_CMD = 93,
	BL702_ROM_SFLASH_CHIP_ERASE = 98,
	BL702_ROM_SFLASH_SECTOR_ERASE = 99,
	BL702_ROM_SFLASH_PROGRAM = 103,
	BL702_ROM_SFLASH_GET_JEDEC_ID = 105,
	BL702_ROM_SFLASH_SET_BURST_WRAP = 110,
	BL702_ROM_SFLASH_DISABLE_BURST_WRAP = 111,
	BL702_ROM_SFLASH_RESET_CONTINUE_READ = 113,
	BL702_ROM_SFLASH_SET_IDBUS_CFG = 114,
	BL702_ROM_SFLASH_READ = 118,
	BL702_ROM_SF_CTRL_SET_OWNER = 133,
	BL702_ROM_SF_CTRL_SET_FLASH_IMAGE_OFFSET = 147,
	BL702_ROM_SF_CFG_INIT_FLASH_GPIO = 158,
};

#define BL702_ROM_API_SLOT_SIZE		4

#define BL702_EF_BASE			0x40007000u
#define BL702_EF_SIZE			0x1000u
#define BL702_EF_DATA_0_WIFI_MAC_LOW	(BL702_EF_BASE + 0x14)
#define BL702_EF_DATA_0_WIFI_MAC_HIGH	(BL702_EF_BASE + 0x18)
#define BL702_EF_DATA_0_KEY_SLOT_5_W2	(BL702_EF_BASE + 0x74)
#define BL702_EF_MAC_PARITY_MASK	0x3fu
#define BL702_DEV_INFO_FLASH_CFG_POS	26
#define BL702_DEV_INFO_FLASH_CFG_MASK	0x3u
#define BL702_DEV_INFO_SF_SWAP_CFG_POS	22
#define BL702_DEV_INFO_SF_SWAP_CFG_MASK	0x3u
#define BL702_FLASH_PIN_CFG_FLASH_CFG_SHIFT	2

#define BL702_XIP_BASE			0x23000000u
#define BL702_FLASH_MAX_SIZE		0x01000000u

struct bl702_mem_window {
	uint32_t base;
	uint32_t size;
};

#define BL702_ITCM_BASE			0x22010000u
#define BL702_ITCM_SIZE			0x00008000u
#define BL702_DTCM_BASE			0x42018000u
#define BL702_DTCM_SIZE			0x00008000u
#define BL702_OCRAM_BASE		0x42020000u
#define BL702_OCRAM_SIZE		0x0000c000u

enum bl702_sf_ctrl_owner {
	BL702_SF_CTRL_OWNER_SAHB = 0,
	BL702_SF_CTRL_OWNER_IAHB = 1,
};

enum bl702_sf_ctrl_io {
	BL702_SF_CTRL_NIO_MODE = 0,
};

struct bl702_sf_ctrl_cfg {
	uint8_t owner;
	uint8_t sahb_clock;
	uint8_t ahb2sif_mode;
	uint8_t clk_delay;
	uint8_t clk_invert;
	uint8_t rx_clk_invert;
	uint8_t do_delay;
	uint8_t di_delay;
	uint8_t oe_delay;
};

#define BL702_SF_CTRL_CFG_SIZE	9

struct __attribute__((packed)) bl702_sflash_cfg {
	uint8_t io_mode;
	uint8_t c_read_support;
	uint8_t clk_delay;
	uint8_t clk_invert;
	uint8_t reset_en_cmd;
	uint8_t reset_cmd;
	uint8_t reset_cread_cmd;
	uint8_t reset_cread_cmd_size;
	uint8_t jedec_id_cmd;
	uint8_t jedec_id_cmd_dmy_clk;
	uint8_t qpi_jedec_id_cmd;
	uint8_t qpi_jedec_id_cmd_dmy_clk;
	uint8_t sector_size_kib;
	uint8_t mid;
	uint16_t page_size;
	uint8_t chip_erase_cmd;
	uint8_t sector_erase_cmd;
	uint8_t blk32_erase_cmd;
	uint8_t blk64_erase_cmd;
	uint8_t write_enable_cmd;
	uint8_t page_program_cmd;
	uint8_t qpage_program_cmd;
	uint8_t qpp_addr_mode;
	uint8_t fast_read_cmd;
	uint8_t fr_dmy_clk;
	uint8_t qpi_fast_read_cmd;
	uint8_t qpi_fr_dmy_clk;
	uint8_t fast_read_do_cmd;
	uint8_t fr_do_dmy_clk;
	uint8_t fast_read_dio_cmd;
	uint8_t fr_dio_dmy_clk;
	uint8_t fast_read_qo_cmd;
	uint8_t fr_qo_dmy_clk;
	uint8_t fast_read_qio_cmd;
	uint8_t fr_qio_dmy_clk;
	uint8_t qpi_fast_read_qio_cmd;
	uint8_t qpi_fr_qio_dmy_clk;
	uint8_t qpi_page_program_cmd;
	uint8_t write_vreg_enable_cmd;
	uint8_t wr_enable_index;
	uint8_t qe_index;
	uint8_t busy_index;
	uint8_t wr_enable_bit;
	uint8_t qe_bit;
	uint8_t busy_bit;
	uint8_t wr_enable_write_reg_len;
	uint8_t wr_enable_read_reg_len;
	uint8_t qe_write_reg_len;
	uint8_t qe_read_reg_len;
	uint8_t release_power_down;
	uint8_t busy_read_reg_len;
	uint8_t read_reg_cmd[4];
	uint8_t write_reg_cmd[4];
	uint8_t enter_qpi;
	uint8_t exit_qpi;
	uint8_t c_read_mode;
	uint8_t c_r_exit;
	uint8_t burst_wrap_cmd;
	uint8_t burst_wrap_cmd_dmy_clk;
	uint8_t burst_wrap_data_mode;
	uint8_t burst_wrap_data;
	uint8_t de_burst_wrap_cmd;
	uint8_t de_burst_wrap_cmd_dmy_clk;
	uint8_t de_burst_wrap_data_mode;
	uint8_t de_burst_wrap_data;
	uint16_t time_e_sector_ms;
	uint16_t time_e32k_ms;
	uint16_t time_e64k_ms;
	uint16_t time_page_pgm_us;
	uint16_t time_ce_ms;
	uint8_t pd_delay;
	uint8_t qe_data;
};

_Static_assert(sizeof(struct bl702_sflash_cfg) == BFLB_ISP_SFLASH_CFG_SIZE, "SPI_Flash_Cfg_Type is 84 bytes");
_Static_assert(offsetof(struct bl702_sflash_cfg, jedec_id_cmd) == 0x08, "jedecIdCmd");
_Static_assert(offsetof(struct bl702_sflash_cfg, sector_size_kib) == 0x0c, "sectorSize");
_Static_assert(offsetof(struct bl702_sflash_cfg, page_size) == 0x0e, "pageSize");
_Static_assert(offsetof(struct bl702_sflash_cfg, sector_erase_cmd) == 0x11, "sectorEraseCmd");
_Static_assert(offsetof(struct bl702_sflash_cfg, write_enable_cmd) == 0x14, "writeEnableCmd");
_Static_assert(offsetof(struct bl702_sflash_cfg, fast_read_cmd) == 0x18, "fastReadCmd");
_Static_assert(offsetof(struct bl702_sflash_cfg, wr_enable_index) == 0x28, "wrEnableIndex");
_Static_assert(offsetof(struct bl702_sflash_cfg, busy_bit) == 0x2d, "busyBit");
_Static_assert(offsetof(struct bl702_sflash_cfg, read_reg_cmd) == 0x34, "readRegCmd");
_Static_assert(offsetof(struct bl702_sflash_cfg, time_e_sector_ms) == 0x48, "timeEsector");
_Static_assert(offsetof(struct bl702_sflash_cfg, time_page_pgm_us) == 0x4e, "timePagePgm");

#endif
