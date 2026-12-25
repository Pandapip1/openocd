/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_PROTO_H
#define BFLB_ISP_PROTO_H

#include <stdint.h>

#define BFLB_ISP_SYNC_BYTE		0x55
#define BFLB_ISP_SYNC_LEN		4

#define BFLB_ISP_HDR_CMD		0
#define BFLB_ISP_HDR_CHECKSUM	1
#define BFLB_ISP_HDR_LEN_LO		2
#define BFLB_ISP_HDR_LEN_HI		3
#define BFLB_ISP_HDR_SIZE		4

#define BFLB_ISP_REPLY_OK		"OK"
#define BFLB_ISP_REPLY_PENDING	"PD"
#define BFLB_ISP_REPLY_FAIL		"FL"
#define BFLB_ISP_REPLY_TOKEN_LEN	2
#define BFLB_ISP_REPLY_LEN_SIZE		2
#define BFLB_ISP_REPLY_ERR_SIZE		2

#define BFLB_ISP_WORD_SIZE		4
#define BFLB_ISP_SHA256_SIZE	32
#define BFLB_ISP_MAC_SIZE		8
#define BFLB_ISP_CRC32_SIZE		4
#define BFLB_ISP_JEDEC_ID_SIZE	4
#define BFLB_ISP_JEDEC_ID_BYTES	3
#define BFLB_ISP_JEDEC_VALID_POS	3
#define BFLB_ISP_JEDEC_VALID	0x80
#define BFLB_ISP_BOOT_INFO_SIZE	24
#define BFLB_ISP_LOADER_MARKER	0xffffffffu
#define BFLB_ISP_STUB_ID		0x5453534fu
#define BFLB_ISP_FLASH_PIN_FROM_EFUSE	0x80u

enum bflb_isp_cmd {
	BFLB_ISP_CMD_GET_BOOT_INFO = 0x10,
	BFLB_ISP_CMD_LOAD_BOOT_HEADER = 0x11,
	BFLB_ISP_CMD_LOAD_SEG_HEADER = 0x17,
	BFLB_ISP_CMD_LOAD_SEG_DATA = 0x18,
	BFLB_ISP_CMD_CHECK_IMAGE = 0x19,
	BFLB_ISP_CMD_RUN_IMAGE = 0x1a,
	BFLB_ISP_CMD_RESET = 0x21,
	BFLB_ISP_CMD_FLASH_ERASE = 0x30,
	BFLB_ISP_CMD_FLASH_WRITE = 0x31,
	BFLB_ISP_CMD_FLASH_READ = 0x32,
	BFLB_ISP_CMD_FLASH_XIP_READ = 0x34,
	BFLB_ISP_CMD_FLASH_READ_JEDEC_ID = 0x36,
	BFLB_ISP_CMD_FLASH_READ_STATUS_REG = 0x37,
	BFLB_ISP_CMD_FLASH_WRITE_STATUS_REG = 0x38,
	BFLB_ISP_CMD_FLASH_WRITE_CHECK = 0x3a,
	BFLB_ISP_CMD_FLASH_SET_PARA = 0x3b,
	BFLB_ISP_CMD_FLASH_CHIP_ERASE = 0x3c,
	BFLB_ISP_CMD_FLASH_READ_SHA = 0x3d,
	BFLB_ISP_CMD_FLASH_XIP_READ_SHA = 0x3e,
	BFLB_ISP_CMD_EFUSE_READ_MAC = 0x42,
	BFLB_ISP_CMD_MEM_WRITE = 0x50,
	BFLB_ISP_CMD_MEM_READ = 0x51,
	BFLB_ISP_CMD_FLASH_XIP_READ_START = 0x60,
	BFLB_ISP_CMD_FLASH_XIP_READ_FINISH = 0x61,
};

enum bflb_isp_err {
	BFLB_ISP_ERR_FLASH_INIT = 0x0001,
	BFLB_ISP_ERR_FLASH_ERASE_PARA = 0x0002,
	BFLB_ISP_ERR_FLASH_ERASE = 0x0003,
	BFLB_ISP_ERR_FLASH_WRITE_PARA = 0x0004,
	BFLB_ISP_ERR_FLASH_WRITE = 0x0006,
	BFLB_ISP_ERR_FLASH_SET_PARA = 0x0008,
	BFLB_ISP_ERR_FLASH_READ_STATUS_REG = 0x0009,
	BFLB_ISP_ERR_FLASH_WRITE_STATUS_REG = 0x000a,
	BFLB_ISP_ERR_CMD_ID = 0x0101,
	BFLB_ISP_ERR_CMD_LEN = 0x0102,
	BFLB_ISP_ERR_CMD_CRC = 0x0103,
	BFLB_ISP_ERR_EFUSE_READ_MAC = 0x0407,
	BFLB_ISP_ERR_MEMORY_READ_PARA = 0x0504,
	BFLB_ISP_ERR_MEMORY_READ_ADDR = 0x0505,
};

struct bflb_isp_addr_len {
	uint32_t addr;
	uint32_t len;
};

#define BFLB_ISP_ADDR_LEN_SIZE		(2 * BFLB_ISP_WORD_SIZE)
#define BFLB_ISP_ERASE_RANGE_SIZE	(2 * BFLB_ISP_WORD_SIZE)
#define BFLB_ISP_STATUS_READ_SIZE	(2 * BFLB_ISP_WORD_SIZE)
#define BFLB_ISP_STATUS_WRITE_SIZE	(3 * BFLB_ISP_WORD_SIZE)
#define BFLB_ISP_STATUS_REG_MAX_LEN	BFLB_ISP_WORD_SIZE
#define BFLB_ISP_SET_PARA_PIN_SIZE	BFLB_ISP_WORD_SIZE

#define BFLB_ISP_SFLASH_CFG_SIZE	84

static inline uint32_t bflb_isp_get_u32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void bflb_isp_put_u32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
	p[2] = (v >> 16) & 0xff;
	p[3] = (v >> 24) & 0xff;
}

static inline uint16_t bflb_isp_get_u16(const uint8_t *p)
{
	return (uint16_t)(p[0] | (p[1] << 8));
}

static inline void bflb_isp_put_u16(uint8_t *p, uint16_t v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
}

static inline uint8_t bflb_isp_checksum(const uint8_t *len_and_payload, uint32_t n)
{
	uint32_t sum = 0;
	for (uint32_t i = 0; i < n; i++)
		sum += len_and_payload[i];
	return sum & 0xff;
}

#endif
