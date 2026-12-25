// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Bouffalo Lab BL702 flash programming over the chip's USB boot ROM.
 * The driver loads an open RAM stub (contrib/loaders/flash/bflb_isp) that speaks the
 * eflash-loader protocol and drives the flash through the ROM's SFlash routines.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "imp.h"
#include <helper/serial.h>
#include <helper/time_support.h>
#include <target/target.h>

#include "../../../contrib/loaders/flash/bflb_isp/bflb_isp_proto.h"
#include "../../../contrib/loaders/flash/bflb_isp/stub/bl702.h"
#include "../../../contrib/loaders/flash/bflb_isp/stub/hash.h"
#include "bflb_isp.h"

#define BFLB_ISP_FLASH_BASE		BL702_XIP_BASE
#define BFLB_ISP_SECTOR_SIZE		4096
#define BFLB_ISP_READ_CHUNK		4096
#define BFLB_ISP_WRITE_CHUNK		4096
#define BFLB_ISP_HEX_MAX		256
#define BFLB_ISP_ROM_SEG_CHUNK		4080
#define BFLB_ISP_PROBE_TIMEOUT_MS	100
#define BFLB_ISP_SYNC_TIMEOUT_MS	200
#define BFLB_ISP_REPLY_TIMEOUT_MS	2000
#define BFLB_ISP_HANDSHAKE_ATTEMPTS	3
#define BFLB_ISP_DRAIN_TIMEOUT_MS	50
#define BFLB_ISP_MAX_REPLY		(BFLB_ISP_REPLY_TOKEN_LEN + BFLB_ISP_REPLY_LEN_SIZE + UINT16_MAX)
#define BFLB_ISP_JEDEC_CAPACITY		2
#define BFLB_ISP_STUB_ID_OFFSET		BFLB_ISP_WORD_SIZE

#define BOOT_HDR_SIZE			176
#define BOOT_HDR_MAGIC_OFF		0
#define BOOT_HDR_MAGIC			0x504e4642u
#define BOOT_HDR_REVISION_OFF		4
#define BOOT_HDR_REVISION		1
#define BOOT_HDR_BOOT_CFG_OFF		116
#define BOOT_CFG_NO_SEGMENT		(1u << 8)
#define BOOT_CFG_CACHE_ENABLE		(1u << 9)
#define BOOT_CFG_CRC_IGNORE		(1u << 16)
#define BOOT_CFG_HASH_IGNORE		(1u << 17)
#define BOOT_HDR_SEGMENT_COUNT_OFF	120
#define BOOT_HDR_IMG_START_OFF		128
#define BOOT_HDR_CRC32_OFF		172
#define SEG_HDR_SIZE			16
#define SEG_HDR_DEST_OFF		0
#define SEG_HDR_LEN_OFF			4
#define SEG_HDR_DATA_CRC_OFF		8
#define SEG_HDR_CRC32_OFF		12

#define HBN_RSV0			0x4000f100u
#define HBN_RSV1			0x4000f104u
#define HBN_WAKEUP_MAGIC		0x4e424845u
#define GLB_SWRST_CFG			0x40000018u
#define GLB_SWRST_CPU_RESET		2u

static const char bflb_isp_reset_request[] = "BOUFFALOLAB5555RESET";
#define RESET_REQUEST_BOOT_REVERT	0
#define RESET_REQUEST_RESET_REVERT	1

static const uint8_t bflb_isp_stub_image[] = {
#include "../../../contrib/loaders/flash/bflb_isp/stub/bflb_isp_stub.inc"
};

enum bflb_isp_device {
	BFLB_ISP_DEVICE_ROM,
	BFLB_ISP_DEVICE_STUB,
	BFLB_ISP_DEVICE_OTHER_LOADER,
};

struct bflb_isp_bank {
	char *port_name;
	struct serial_port *port;
	bool session;
	bool probed;
	uint16_t device_error;
};

static int send_frame(struct bflb_isp_bank *b, uint8_t cmd, const uint8_t *payload, uint32_t len)
{
	uint8_t frame[BFLB_ISP_HDR_SIZE + BFLB_ISP_WORD_SIZE + BFLB_ISP_WRITE_CHUNK];
	if (len > sizeof(frame) - BFLB_ISP_HDR_SIZE) {
		LOG_ERROR("bflb_isp: frame payload of %" PRIu32 " bytes is too long", len);
		return ERROR_FAIL;
	}
	frame[BFLB_ISP_HDR_CMD] = cmd;
	bflb_isp_put_u16(frame + BFLB_ISP_HDR_LEN_LO, len);
	frame[BFLB_ISP_HDR_CHECKSUM] = bflb_isp_checksum(frame + BFLB_ISP_HDR_LEN_LO, 2) +
		bflb_isp_checksum(payload, len);
	if (len)
		memcpy(frame + BFLB_ISP_HDR_SIZE, payload, len);
	int retval = serial_write(b->port, frame, BFLB_ISP_HDR_SIZE + len);
	return retval == ERROR_OK ? serial_drain(b->port) : retval;
}

static int read_exact(struct bflb_isp_bank *b, uint8_t *data, uint32_t len, unsigned int timeout_ms)
{
	uint32_t got = 0;
	while (got < len) {
		size_t n = 0;
		int retval = serial_read(b->port, data + got, len - got, timeout_ms, &n);
		if (retval != ERROR_OK)
			return retval;
		if (n == 0)
			return ERROR_TIMEOUT_REACHED;
		got += n;
	}
	return ERROR_OK;
}

static int discard_input(struct bflb_isp_bank *b)
{
	uint8_t junk[BFLB_ISP_READ_CHUNK];
	for (uint32_t total = 0; total <= BFLB_ISP_MAX_REPLY; ) {
		size_t n = 0;
		int retval = serial_read(b->port, junk, sizeof(junk), BFLB_ISP_DRAIN_TIMEOUT_MS, &n);
		if (retval != ERROR_OK || n == 0)
			return retval;
		total += n;
	}
	LOG_ERROR("bflb_isp: %s keeps sending after more than %u bytes, longer than any reply", b->port_name,
		BFLB_ISP_MAX_REPLY);
	return ERROR_FAIL;
}

enum reply_silence {
	SILENCE_IS_ERROR,
	SILENCE_IS_EXPECTED,
};

static int read_reply_as(struct bflb_isp_bank *b, uint8_t cmd, uint8_t *data, uint32_t *len, uint32_t cap,
	unsigned int timeout_ms, enum reply_silence silence, uint32_t max_pending)
{
	uint8_t token[BFLB_ISP_REPLY_TOKEN_LEN];
	for (uint32_t pending = 0; ; pending++) {
		if (pending > max_pending) {
			LOG_ERROR("bflb_isp: more than %" PRIu32 " pending replies to command 0x%02x", max_pending, cmd);
			return ERROR_FAIL;
		}
		int retval = read_exact(b, token, sizeof(token), timeout_ms);
		if (retval != ERROR_OK) {
			if (silence == SILENCE_IS_EXPECTED)
				LOG_DEBUG("bflb_isp: no reply to command 0x%02x within %u ms", cmd, timeout_ms);
			else
				LOG_ERROR("bflb_isp: no reply to command 0x%02x within %u ms", cmd, timeout_ms);
			return retval;
		}
		if (memcmp(token, BFLB_ISP_REPLY_PENDING, BFLB_ISP_REPLY_TOKEN_LEN) == 0)
			continue;
		break;
	}
	if (memcmp(token, BFLB_ISP_REPLY_FAIL, BFLB_ISP_REPLY_TOKEN_LEN) == 0) {
		uint8_t code[BFLB_ISP_REPLY_ERR_SIZE];
		int retval = read_exact(b, code, sizeof(code), timeout_ms);
		b->device_error = retval == ERROR_OK ? bflb_isp_get_u16(code) : 0;
		LOG_ERROR("bflb_isp: command 0x%02x failed with device error 0x%04x", cmd, b->device_error);
		return ERROR_FAIL;
	}
	if (memcmp(token, BFLB_ISP_REPLY_OK, BFLB_ISP_REPLY_TOKEN_LEN) != 0) {
		LOG_ERROR("bflb_isp: unexpected reply %02x %02x to command 0x%02x", token[0], token[1], cmd);
		return ERROR_FAIL;
	}
	if (!data)
		return ERROR_OK;
	uint8_t n[BFLB_ISP_REPLY_LEN_SIZE];
	int retval = read_exact(b, n, sizeof(n), timeout_ms);
	if (retval != ERROR_OK)
		return retval;
	*len = bflb_isp_get_u16(n);
	if (*len > cap) {
		LOG_ERROR("bflb_isp: reply to command 0x%02x has %" PRIu32 " bytes, expected at most %" PRIu32,
			cmd, *len, cap);
		return ERROR_FAIL;
	}
	return read_exact(b, data, *len, timeout_ms);
}

static int read_reply(struct bflb_isp_bank *b, uint8_t cmd, uint8_t *data, uint32_t *len, uint32_t cap,
	unsigned int timeout_ms)
{
	return read_reply_as(b, cmd, data, len, cap, timeout_ms, SILENCE_IS_ERROR, 0);
}

static int command(struct bflb_isp_bank *b, uint8_t cmd, const uint8_t *payload, uint32_t len,
	uint8_t *reply, uint32_t *reply_len, uint32_t reply_cap)
{
	int retval = send_frame(b, cmd, payload, len);
	if (retval != ERROR_OK)
		return retval;
	return read_reply(b, cmd, reply, reply_len, reply_cap, BFLB_ISP_REPLY_TIMEOUT_MS);
}

static bool send_sync(struct bflb_isp_bank *b)
{
	const uint8_t sync_bytes[BFLB_ISP_SYNC_LEN] = {
		BFLB_ISP_SYNC_BYTE, BFLB_ISP_SYNC_BYTE, BFLB_ISP_SYNC_BYTE, BFLB_ISP_SYNC_BYTE
	};
	uint8_t token[BFLB_ISP_REPLY_TOKEN_LEN];
	if (serial_write(b->port, sync_bytes, sizeof(sync_bytes)) != ERROR_OK || serial_drain(b->port) != ERROR_OK)
		return false;
	return read_exact(b, token, sizeof(token), BFLB_ISP_SYNC_TIMEOUT_MS) == ERROR_OK &&
		memcmp(token, BFLB_ISP_REPLY_OK, BFLB_ISP_REPLY_TOKEN_LEN) == 0;
}

static int send_reset_request(struct bflb_isp_bank *b)
{
	uint8_t req[sizeof(bflb_isp_reset_request) + 1];
	memcpy(req, bflb_isp_reset_request, sizeof(bflb_isp_reset_request) - 1);
	req[sizeof(bflb_isp_reset_request) - 1] = RESET_REQUEST_BOOT_REVERT;
	req[sizeof(bflb_isp_reset_request)] = RESET_REQUEST_RESET_REVERT;
	int retval = serial_write(b->port, req, sizeof(req));
	return retval == ERROR_OK ? serial_drain(b->port) : retval;
}

static int handshake(struct bflb_isp_bank *b)
{
	for (unsigned int attempt = 0; attempt < BFLB_ISP_HANDSHAKE_ATTEMPTS; attempt++) {
		if (attempt) {
			int retval = send_reset_request(b);
			if (retval == ERROR_OK)
				retval = discard_input(b);
			if (retval != ERROR_OK)
				return retval;
		}
		if (send_sync(b))
			return ERROR_OK;
	}
	LOG_ERROR("bflb_isp: no answer to %u handshakes on %s", BFLB_ISP_HANDSHAKE_ATTEMPTS, b->port_name);
	return ERROR_FAIL;
}

static int boot_info(struct bflb_isp_bank *b, unsigned int timeout_ms, enum reply_silence silence,
	enum bflb_isp_device *device)
{
	uint8_t info[BFLB_ISP_BOOT_INFO_SIZE];
	uint32_t len = 0;
	int retval = send_frame(b, BFLB_ISP_CMD_GET_BOOT_INFO, NULL, 0);
	if (retval == ERROR_OK)
		retval = read_reply_as(b, BFLB_ISP_CMD_GET_BOOT_INFO, info, &len, sizeof(info), timeout_ms, silence, 0);
	if (retval != ERROR_OK)
		return retval;
	if (len != sizeof(info)) {
		LOG_ERROR("bflb_isp: boot info has %" PRIu32 " bytes, expected %zu", len, sizeof(info));
		return ERROR_FAIL;
	}
	if (bflb_isp_get_u32(info) != BFLB_ISP_LOADER_MARKER)
		*device = BFLB_ISP_DEVICE_ROM;
	else if (bflb_isp_get_u32(info + BFLB_ISP_STUB_ID_OFFSET) == BFLB_ISP_STUB_ID)
		*device = BFLB_ISP_DEVICE_STUB;
	else
		*device = BFLB_ISP_DEVICE_OTHER_LOADER;
	return ERROR_OK;
}

static void build_boot_header(uint8_t hdr[BOOT_HDR_SIZE])
{
	memset(hdr, 0, BOOT_HDR_SIZE);
	bflb_isp_put_u32(hdr + BOOT_HDR_MAGIC_OFF, BOOT_HDR_MAGIC);
	bflb_isp_put_u32(hdr + BOOT_HDR_REVISION_OFF, BOOT_HDR_REVISION);
	bflb_isp_put_u32(hdr + BOOT_HDR_BOOT_CFG_OFF,
		BOOT_CFG_NO_SEGMENT | BOOT_CFG_CACHE_ENABLE | BOOT_CFG_CRC_IGNORE | BOOT_CFG_HASH_IGNORE);
	bflb_isp_put_u32(hdr + BOOT_HDR_SEGMENT_COUNT_OFF, 1);
	bflb_isp_put_u32(hdr + BOOT_HDR_IMG_START_OFF, BL702_ITCM_BASE);
	bflb_isp_put_u32(hdr + BOOT_HDR_CRC32_OFF, crc32_ieee(hdr, BOOT_HDR_CRC32_OFF));
}

static int mem_write_frame(struct bflb_isp_bank *b, uint32_t addr, uint32_t value)
{
	uint8_t payload[2 * BFLB_ISP_WORD_SIZE];
	bflb_isp_put_u32(payload, addr);
	bflb_isp_put_u32(payload + BFLB_ISP_WORD_SIZE, value);
	return send_frame(b, BFLB_ISP_CMD_MEM_WRITE, payload, sizeof(payload));
}

static int load_stub(struct bflb_isp_bank *b)
{
	uint8_t hdr[BOOT_HDR_SIZE];
	build_boot_header(hdr);
	int retval = command(b, BFLB_ISP_CMD_LOAD_BOOT_HEADER, hdr, sizeof(hdr), NULL, NULL, 0);
	if (retval != ERROR_OK)
		return retval;
	uint8_t seg[SEG_HDR_SIZE];
	uint8_t echo[SEG_HDR_SIZE];
	uint32_t echo_len = 0;
	bflb_isp_put_u32(seg + SEG_HDR_DEST_OFF, BL702_ITCM_BASE);
	bflb_isp_put_u32(seg + SEG_HDR_LEN_OFF, sizeof(bflb_isp_stub_image));
	bflb_isp_put_u32(seg + SEG_HDR_DATA_CRC_OFF, crc32_ieee(bflb_isp_stub_image, sizeof(bflb_isp_stub_image)));
	bflb_isp_put_u32(seg + SEG_HDR_CRC32_OFF, crc32_ieee(seg, SEG_HDR_CRC32_OFF));
	retval = command(b, BFLB_ISP_CMD_LOAD_SEG_HEADER, seg, sizeof(seg), echo, &echo_len, sizeof(echo));
	if (retval != ERROR_OK)
		return retval;
	for (uint32_t done = 0; done < sizeof(bflb_isp_stub_image); ) {
		uint32_t n = sizeof(bflb_isp_stub_image) - done;
		if (n > BFLB_ISP_ROM_SEG_CHUNK)
			n = BFLB_ISP_ROM_SEG_CHUNK;
		retval = command(b, BFLB_ISP_CMD_LOAD_SEG_DATA, bflb_isp_stub_image + done, n, NULL, NULL, 0);
		if (retval != ERROR_OK)
			return retval;
		done += n;
	}
	retval = command(b, BFLB_ISP_CMD_CHECK_IMAGE, NULL, 0, NULL, NULL, 0);
	if (retval != ERROR_OK)
		return retval;
	const uint32_t run[][2] = {
		{ HBN_RSV0, HBN_WAKEUP_MAGIC },
		{ HBN_RSV1, BL702_ITCM_BASE },
		{ GLB_SWRST_CFG, 0 },
	};
	for (size_t i = 0; i < ARRAY_SIZE(run); i++) {
		retval = mem_write_frame(b, run[i][0], run[i][1]);
		if (retval == ERROR_OK)
			retval = read_reply(b, BFLB_ISP_CMD_MEM_WRITE, NULL, NULL, 0, BFLB_ISP_REPLY_TIMEOUT_MS);
		if (retval != ERROR_OK)
			return retval;
	}
	retval = mem_write_frame(b, GLB_SWRST_CFG, GLB_SWRST_CPU_RESET);
	return retval == ERROR_OK ? discard_input(b) : retval;
}

static int open_session(struct bflb_isp_bank *b)
{
	if (b->session)
		return ERROR_OK;
	if (!b->port) {
		int retval = serial_open(b->port_name, &b->port);
		if (retval != ERROR_OK)
			return retval;
	}
	enum bflb_isp_device device;
	if (boot_info(b, BFLB_ISP_PROBE_TIMEOUT_MS, SILENCE_IS_EXPECTED, &device) != ERROR_OK) {
		int retval = discard_input(b);
		if (retval == ERROR_OK)
			retval = handshake(b);
		if (retval == ERROR_OK)
			retval = boot_info(b, BFLB_ISP_REPLY_TIMEOUT_MS, SILENCE_IS_ERROR, &device);
		if (retval != ERROR_OK)
			return retval;
	}
	if (device == BFLB_ISP_DEVICE_OTHER_LOADER) {
		LOG_ERROR("bflb_isp: another flash loader is running on %s; reconnect the chip to its boot ROM",
			b->port_name);
		return ERROR_FAIL;
	}
	if (device == BFLB_ISP_DEVICE_ROM) {
		int retval = load_stub(b);
		if (retval == ERROR_OK)
			retval = handshake(b);
		if (retval == ERROR_OK)
			retval = boot_info(b, BFLB_ISP_REPLY_TIMEOUT_MS, SILENCE_IS_ERROR, &device);
		if (retval != ERROR_OK)
			return retval;
		if (device != BFLB_ISP_DEVICE_STUB) {
			LOG_ERROR("bflb_isp: the stub did not start after loading");
			return ERROR_FAIL;
		}
	}
	b->session = true;
	return ERROR_OK;
}

static int set_para(struct bflb_isp_bank *b)
{
	uint8_t flash_set[BFLB_ISP_SET_PARA_PIN_SIZE];
	bflb_isp_put_u32(flash_set, BFLB_ISP_FLASH_PIN_FROM_EFUSE);
	return command(b, BFLB_ISP_CMD_FLASH_SET_PARA, flash_set, sizeof(flash_set), NULL, NULL, 0);
}

static int bflb_isp_probe(struct flash_bank *bank)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	b->probed = false;
	int retval = open_session(b);
	if (retval == ERROR_OK)
		retval = set_para(b);
	uint8_t id[BFLB_ISP_JEDEC_ID_SIZE];
	uint32_t len = 0;
	if (retval == ERROR_OK)
		retval = command(b, BFLB_ISP_CMD_FLASH_READ_JEDEC_ID, NULL, 0, id, &len, sizeof(id));
	if (retval != ERROR_OK)
		return retval;
	uint8_t capacity = id[BFLB_ISP_JEDEC_CAPACITY];
	if (len != sizeof(id) || capacity >= 32 || (1u << capacity) > BL702_FLASH_MAX_SIZE ||
			(1u << capacity) < BFLB_ISP_SECTOR_SIZE) {
		LOG_ERROR("bflb_isp: unusable flash JEDEC id %02x %02x %02x", id[0], id[1], id[2]);
		return ERROR_FAIL;
	}
	free(bank->sectors);
	bank->size = 1u << capacity;
	bank->num_sectors = bank->size / BFLB_ISP_SECTOR_SIZE;
	bank->sectors = alloc_block_array(0, BFLB_ISP_SECTOR_SIZE, bank->num_sectors);
	if (!bank->sectors)
		return ERROR_FAIL;
	LOG_INFO("bflb_isp: flash JEDEC id %02x %02x %02x, %" PRIu32 " KiB", id[0], id[1], id[2], bank->size / 1024);
	b->probed = true;
	return ERROR_OK;
}

static int bflb_isp_auto_probe(struct flash_bank *bank)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	return b->probed ? ERROR_OK : bflb_isp_probe(bank);
}

static int bflb_isp_read(struct flash_bank *bank, uint8_t *buffer, uint32_t offset, uint32_t count)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	int retval = bflb_isp_auto_probe(bank);
	while (retval == ERROR_OK && count) {
		uint32_t n = count < BFLB_ISP_READ_CHUNK ? count : BFLB_ISP_READ_CHUNK;
		uint8_t req[BFLB_ISP_ADDR_LEN_SIZE];
		uint32_t len = 0;
		bflb_isp_put_u32(req, offset);
		bflb_isp_put_u32(req + BFLB_ISP_WORD_SIZE, n);
		retval = command(b, BFLB_ISP_CMD_FLASH_READ, req, sizeof(req), buffer, &len, n);
		if (retval == ERROR_OK && len != n) {
			LOG_ERROR("bflb_isp: read of %" PRIu32 " bytes at 0x%08" PRIx32 " returned %" PRIu32, n, offset, len);
			retval = ERROR_FAIL;
		}
		buffer += n;
		offset += n;
		count -= n;
	}
	return retval;
}

static int bflb_isp_erase(struct flash_bank *bank, unsigned int first, unsigned int last)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	int retval = bflb_isp_auto_probe(bank);
	if (retval != ERROR_OK)
		return retval;
	uint8_t range[BFLB_ISP_ERASE_RANGE_SIZE];
	bflb_isp_put_u32(range, bank->sectors[first].offset);
	bflb_isp_put_u32(range + BFLB_ISP_WORD_SIZE, bank->sectors[last].offset + bank->sectors[last].size - 1);
	retval = send_frame(b, BFLB_ISP_CMD_FLASH_ERASE, range, sizeof(range));
	if (retval != ERROR_OK)
		return retval;
	return read_reply_as(b, BFLB_ISP_CMD_FLASH_ERASE, NULL, NULL, 0, BFLB_ISP_REPLY_TIMEOUT_MS, SILENCE_IS_ERROR,
		last - first);
}

static int bflb_isp_write(struct flash_bank *bank, const uint8_t *buffer, uint32_t offset, uint32_t count)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	uint8_t frame[BFLB_ISP_WORD_SIZE + BFLB_ISP_WRITE_CHUNK];
	int retval = bflb_isp_auto_probe(bank);
	while (retval == ERROR_OK && count) {
		uint32_t n = count < BFLB_ISP_WRITE_CHUNK ? count : BFLB_ISP_WRITE_CHUNK;
		bflb_isp_put_u32(frame, offset);
		memcpy(frame + BFLB_ISP_WORD_SIZE, buffer, n);
		retval = command(b, BFLB_ISP_CMD_FLASH_WRITE, frame, BFLB_ISP_WORD_SIZE + n, NULL, NULL, 0);
		buffer += n;
		offset += n;
		count -= n;
	}
	if (retval == ERROR_OK)
		retval = command(b, BFLB_ISP_CMD_FLASH_WRITE_CHECK, NULL, 0, NULL, NULL, 0);
	return retval;
}

static int device_sha256(struct bflb_isp_bank *b, uint8_t cmd, uint32_t offset, uint32_t count,
	uint8_t digest[SHA256_DIGEST_SIZE])
{
	uint8_t req[BFLB_ISP_ADDR_LEN_SIZE];
	uint32_t len = 0;
	bflb_isp_put_u32(req, offset);
	bflb_isp_put_u32(req + BFLB_ISP_WORD_SIZE, count);
	int retval = command(b, cmd, req, sizeof(req), digest, &len, SHA256_DIGEST_SIZE);
	if (retval == ERROR_OK && len != SHA256_DIGEST_SIZE) {
		LOG_ERROR("bflb_isp: SHA-256 reply has %" PRIu32 " bytes", len);
		retval = ERROR_FAIL;
	}
	return retval;
}

static int xip_sha256(struct bflb_isp_bank *b, uint32_t offset, uint32_t count, uint8_t digest[SHA256_DIGEST_SIZE])
{
	int retval = command(b, BFLB_ISP_CMD_FLASH_XIP_READ_START, NULL, 0, NULL, NULL, 0);
	if (retval != ERROR_OK)
		return retval;
	retval = device_sha256(b, BFLB_ISP_CMD_FLASH_XIP_READ_SHA, offset, count, digest);
	int finish = command(b, BFLB_ISP_CMD_FLASH_XIP_READ_FINISH, NULL, 0, NULL, NULL, 0);
	return retval != ERROR_OK ? retval : finish;
}

static int bflb_isp_verify(struct flash_bank *bank, const uint8_t *buffer, uint32_t offset, uint32_t count)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	int retval = bflb_isp_auto_probe(bank);
	if (retval != ERROR_OK)
		return retval;
	uint8_t device[SHA256_DIGEST_SIZE];
	retval = xip_sha256(b, offset, count, device);
	if (retval != ERROR_OK)
		return retval;
	struct sha256 h;
	uint8_t host[SHA256_DIGEST_SIZE];
	sha256_init(&h);
	sha256_update(&h, buffer, count);
	sha256_final(&h, host);
	if (memcmp(host, device, SHA256_DIGEST_SIZE) != 0) {
		LOG_ERROR("bflb_isp: flash at 0x%08" PRIx32 "+0x%" PRIx32 " differs from the image (SHA-256)", offset, count);
		return ERROR_FAIL;
	}
	return ERROR_OK;
}

static int bflb_isp_info(struct flash_bank *bank, struct command_invocation *cmd)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	command_print_sameline(cmd, "BL702 flash over the USB boot ROM on %s", b->port_name);
	return ERROR_OK;
}

static void bflb_isp_free(struct flash_bank *bank)
{
	struct bflb_isp_bank *b = bank->driver_priv;
	if (!b)
		return;
	serial_close(b->port);
	free(b->port_name);
	free(b);
	bank->driver_priv = NULL;
}

/* flash bank <name> bflb_isp <base> 0 0 0 <target> <serial port> */
FLASH_BANK_COMMAND_HANDLER(bflb_isp_flash_bank_command)
{
	if (CMD_ARGC < 7)
		return ERROR_COMMAND_SYNTAX_ERROR;
	if (bank->base != BFLB_ISP_FLASH_BASE) {
		LOG_ERROR("bflb_isp: flash bank base must be 0x%08x", BFLB_ISP_FLASH_BASE);
		return ERROR_COMMAND_ARGUMENT_INVALID;
	}
	struct bflb_isp_bank *b = calloc(1, sizeof(*b));
	if (!b)
		return ERROR_FAIL;
	b->port_name = strdup(CMD_ARGV[6]);
	if (!b->port_name) {
		free(b);
		return ERROR_FAIL;
	}
	bflb_isp_sim_register();
	bank->driver_priv = b;
	return ERROR_OK;
}

static void print_hex(struct command_invocation *cmd, const uint8_t *data, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++)
		command_print_sameline(cmd, "%02x", data[i]);
}

static int command_bank(struct command_invocation *cmd, struct flash_bank **bank, struct bflb_isp_bank **b)
{
	int retval = CALL_COMMAND_HANDLER(flash_command_get_bank, 0, bank);
	if (retval != ERROR_OK)
		return retval;
	if ((*bank)->driver != &bflb_isp_flash) {
		command_print(cmd, "flash bank %s is not a bflb_isp bank", (*bank)->name);
		return ERROR_FLASH_BANK_INVALID;
	}
	*b = (*bank)->driver_priv;
	return bflb_isp_auto_probe(*bank);
}

static int device_failure(struct command_invocation *cmd, struct bflb_isp_bank *b, int retval)
{
	if (b->device_error)
		command_print(cmd, "device error 0x%04x", b->device_error);
	b->device_error = 0;
	return retval;
}

static int dump_command(struct command_invocation *cmd, uint8_t op, uint32_t addr, uint32_t len)
{
	struct flash_bank *bank;
	struct bflb_isp_bank *b;
	int retval = command_bank(cmd, &bank, &b);
	if (retval != ERROR_OK)
		return retval;
	if (len > BFLB_ISP_HEX_MAX) {
		command_print(cmd, "at most %u bytes", BFLB_ISP_HEX_MAX);
		return ERROR_COMMAND_ARGUMENT_INVALID;
	}
	uint8_t req[BFLB_ISP_ADDR_LEN_SIZE];
	uint8_t data[BFLB_ISP_HEX_MAX];
	uint32_t got = 0;
	bflb_isp_put_u32(req, addr);
	bflb_isp_put_u32(req + BFLB_ISP_WORD_SIZE, len);
	if (op == BFLB_ISP_CMD_FLASH_XIP_READ) {
		retval = command(b, BFLB_ISP_CMD_FLASH_XIP_READ_START, NULL, 0, NULL, NULL, 0);
		if (retval == ERROR_OK)
			retval = command(b, op, req, sizeof(req), data, &got, len);
		int finish = command(b, BFLB_ISP_CMD_FLASH_XIP_READ_FINISH, NULL, 0, NULL, NULL, 0);
		retval = retval != ERROR_OK ? retval : finish;
	} else {
		retval = command(b, op, req, sizeof(req), data, &got, len);
	}
	if (retval != ERROR_OK)
		return device_failure(cmd, b, retval);
	print_hex(cmd, data, got);
	return ERROR_OK;
}

COMMAND_HANDLER(bflb_isp_handle_read_mem)
{
	if (CMD_ARGC != 3)
		return ERROR_COMMAND_SYNTAX_ERROR;
	uint32_t addr, len;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], addr);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	return dump_command(CMD, BFLB_ISP_CMD_MEM_READ, addr, len);
}

COMMAND_HANDLER(bflb_isp_handle_xip_read)
{
	if (CMD_ARGC != 3)
		return ERROR_COMMAND_SYNTAX_ERROR;
	uint32_t offset, len;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], offset);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	return dump_command(CMD, BFLB_ISP_CMD_FLASH_XIP_READ, offset, len);
}

static int sha_command(struct command_invocation *cmd, bool xip, uint32_t offset, uint32_t len)
{
	struct flash_bank *bank;
	struct bflb_isp_bank *b;
	int retval = command_bank(cmd, &bank, &b);
	if (retval != ERROR_OK)
		return retval;
	uint8_t digest[SHA256_DIGEST_SIZE];
	retval = xip ? xip_sha256(b, offset, len, digest) :
		device_sha256(b, BFLB_ISP_CMD_FLASH_READ_SHA, offset, len, digest);
	if (retval != ERROR_OK)
		return device_failure(cmd, b, retval);
	print_hex(cmd, digest, sizeof(digest));
	return ERROR_OK;
}

COMMAND_HANDLER(bflb_isp_handle_sha256)
{
	if (CMD_ARGC != 3)
		return ERROR_COMMAND_SYNTAX_ERROR;
	uint32_t offset, len;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], offset);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	return sha_command(CMD, false, offset, len);
}

COMMAND_HANDLER(bflb_isp_handle_xip_sha256)
{
	if (CMD_ARGC != 3)
		return ERROR_COMMAND_SYNTAX_ERROR;
	uint32_t offset, len;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], offset);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	return sha_command(CMD, true, offset, len);
}

COMMAND_HANDLER(bflb_isp_handle_read_status_reg)
{
	if (CMD_ARGC != 3)
		return ERROR_COMMAND_SYNTAX_ERROR;
	uint32_t reg_cmd, len;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], reg_cmd);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	struct flash_bank *bank;
	struct bflb_isp_bank *b;
	int retval = command_bank(CMD, &bank, &b);
	if (retval != ERROR_OK)
		return retval;
	uint8_t req[BFLB_ISP_STATUS_READ_SIZE];
	uint8_t value[BFLB_ISP_STATUS_REG_MAX_LEN];
	uint32_t got = 0;
	bflb_isp_put_u32(req, reg_cmd);
	bflb_isp_put_u32(req + BFLB_ISP_WORD_SIZE, len);
	retval = command(b, BFLB_ISP_CMD_FLASH_READ_STATUS_REG, req, sizeof(req), value, &got, sizeof(value));
	if (retval != ERROR_OK)
		return device_failure(CMD, b, retval);
	print_hex(CMD, value, got);
	return ERROR_OK;
}

COMMAND_HANDLER(bflb_isp_handle_write_status_reg)
{
	if (CMD_ARGC != 4)
		return ERROR_COMMAND_SYNTAX_ERROR;
	uint32_t reg_cmd, len, value;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], reg_cmd);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[2], len);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[3], value);
	struct flash_bank *bank;
	struct bflb_isp_bank *b;
	int retval = command_bank(CMD, &bank, &b);
	if (retval != ERROR_OK)
		return retval;
	uint8_t req[BFLB_ISP_STATUS_WRITE_SIZE];
	bflb_isp_put_u32(req, reg_cmd);
	bflb_isp_put_u32(req + BFLB_ISP_WORD_SIZE, len);
	bflb_isp_put_u32(req + 2 * BFLB_ISP_WORD_SIZE, value);
	retval = command(b, BFLB_ISP_CMD_FLASH_WRITE_STATUS_REG, req, sizeof(req), NULL, NULL, 0);
	return retval == ERROR_OK ? ERROR_OK : device_failure(CMD, b, retval);
}

COMMAND_HANDLER(bflb_isp_handle_read_mac)
{
	if (CMD_ARGC != 1)
		return ERROR_COMMAND_SYNTAX_ERROR;
	struct flash_bank *bank;
	struct bflb_isp_bank *b;
	int retval = command_bank(CMD, &bank, &b);
	if (retval != ERROR_OK)
		return retval;
	uint8_t reply[BFLB_ISP_MAC_SIZE + BFLB_ISP_CRC32_SIZE];
	uint32_t got = 0;
	retval = command(b, BFLB_ISP_CMD_EFUSE_READ_MAC, NULL, 0, reply, &got, sizeof(reply));
	if (retval != ERROR_OK)
		return device_failure(CMD, b, retval);
	if (got != sizeof(reply) ||
			bflb_isp_get_u32(reply + BFLB_ISP_MAC_SIZE) != crc32_ieee(reply, BFLB_ISP_MAC_SIZE)) {
		command_print(CMD, "MAC reply failed its CRC32");
		return ERROR_FAIL;
	}
	print_hex(CMD, reply, BFLB_ISP_MAC_SIZE);
	return ERROR_OK;
}

static const struct command_registration bflb_isp_exec_command_handlers[] = {
	{ .name = "read_mem", .handler = bflb_isp_handle_read_mem, .mode = COMMAND_EXEC,
		.usage = "bank_id address length", .help = "read chip RAM through the stub" },
	{ .name = "sha256", .handler = bflb_isp_handle_sha256, .mode = COMMAND_EXEC,
		.usage = "bank_id offset length", .help = "SHA-256 of flash computed on the chip" },
	{ .name = "xip_sha256", .handler = bflb_isp_handle_xip_sha256, .mode = COMMAND_EXEC,
		.usage = "bank_id offset length", .help = "SHA-256 of flash read through the XIP window" },
	{ .name = "xip_read", .handler = bflb_isp_handle_xip_read, .mode = COMMAND_EXEC,
		.usage = "bank_id offset length", .help = "read flash through the XIP window" },
	{ .name = "read_status_reg", .handler = bflb_isp_handle_read_status_reg, .mode = COMMAND_EXEC,
		.usage = "bank_id command length", .help = "read a flash status register" },
	{ .name = "write_status_reg", .handler = bflb_isp_handle_write_status_reg, .mode = COMMAND_EXEC,
		.usage = "bank_id command length value", .help = "write a flash status register" },
	{ .name = "read_mac", .handler = bflb_isp_handle_read_mac, .mode = COMMAND_EXEC,
		.usage = "bank_id", .help = "read the chip's MAC address (eFuse, read only)" },
	COMMAND_REGISTRATION_DONE
};

static const struct command_registration bflb_isp_command_handlers[] = {
	{ .name = "bflb_isp", .mode = COMMAND_ANY, .help = "bflb_isp flash command group", .usage = "",
		.chain = bflb_isp_exec_command_handlers },
	COMMAND_REGISTRATION_DONE
};

const struct flash_driver bflb_isp_flash = {
	.name = "bflb_isp",
	.commands = bflb_isp_command_handlers,
	.flash_bank_command = bflb_isp_flash_bank_command,
	.erase = bflb_isp_erase,
	.write = bflb_isp_write,
	.read = bflb_isp_read,
	.verify = bflb_isp_verify,
	.probe = bflb_isp_probe,
	.auto_probe = bflb_isp_auto_probe,
	.erase_check = default_flash_blank_check,
	.info = bflb_isp_info,
	.free_driver_priv = bflb_isp_free,
};

const uint8_t *bflb_isp_stub(uint32_t *len)
{
	*len = sizeof(bflb_isp_stub_image);
	return bflb_isp_stub_image;
}
