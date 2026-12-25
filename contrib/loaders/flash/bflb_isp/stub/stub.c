// SPDX-License-Identifier: GPL-2.0-or-later

#include "stub.h"
#include <stddef.h>

#include "hash.h"

struct stub_cmd {
	uint8_t id;
	uint32_t min_len;
	uint32_t max_len;
	void (*handler)(struct stub *s, const uint8_t *payload, uint32_t len);
};

static void send_raw(struct stub *s, const uint8_t *data, uint32_t len)
{
	s->pf->send(s->pf->ctx, data, len);
}

static void reply_ok(struct stub *s)
{
	send_raw(s, (const uint8_t *)BFLB_ISP_REPLY_OK, BFLB_ISP_REPLY_TOKEN_LEN);
}

static void reply_pending(struct stub *s)
{
	send_raw(s, (const uint8_t *)BFLB_ISP_REPLY_PENDING, BFLB_ISP_REPLY_TOKEN_LEN);
}

static void reply_fail(struct stub *s, enum bflb_isp_err err)
{
	uint8_t code[BFLB_ISP_REPLY_ERR_SIZE];
	bflb_isp_put_u16(code, err);
	send_raw(s, (const uint8_t *)BFLB_ISP_REPLY_FAIL, BFLB_ISP_REPLY_TOKEN_LEN);
	send_raw(s, code, sizeof(code));
}

static void reply_data(struct stub *s, const uint8_t *data, uint32_t len)
{
	uint8_t n[BFLB_ISP_REPLY_LEN_SIZE];
	bflb_isp_put_u16(n, len);
	reply_ok(s);
	send_raw(s, n, sizeof(n));
	send_raw(s, data, len);
}

static void cmd_get_boot_info(struct stub *s, const uint8_t *payload, uint32_t len)
{
	uint8_t info[BFLB_ISP_BOOT_INFO_SIZE] = {0};
	bflb_isp_put_u32(info, BFLB_ISP_LOADER_MARKER);
	bflb_isp_put_u32(info + BFLB_ISP_WORD_SIZE, BFLB_ISP_STUB_ID);
	reply_data(s, info, sizeof(info));
}

static void cmd_reset(struct stub *s, const uint8_t *payload, uint32_t len)
{
	reply_ok(s);
	s->reset_requested = true;
}

static void cmd_set_para(struct stub *s, const uint8_t *payload, uint32_t len)
{
	const uint8_t *cfg = len == BFLB_ISP_SET_PARA_PIN_SIZE + BFLB_ISP_SFLASH_CFG_SIZE ?
		payload + BFLB_ISP_SET_PARA_PIN_SIZE : NULL;
	if (len != BFLB_ISP_SET_PARA_PIN_SIZE && !cfg) {
		reply_fail(s, BFLB_ISP_ERR_CMD_LEN);
		return;
	}
	if (s->pf->flash_set_para(s->pf->ctx, bflb_isp_get_u32(payload), cfg) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_SET_PARA);
		return;
	}
	reply_ok(s);
}

static void cmd_jedec_id(struct stub *s, const uint8_t *payload, uint32_t len)
{
	uint8_t id[BFLB_ISP_JEDEC_ID_SIZE] = {0};
	if (s->pf->flash_jedec_id(s->pf->ctx, id) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_INIT);
		return;
	}
	bool all_zero = true;
	bool all_ones = true;
	for (uint32_t i = 0; i < BFLB_ISP_JEDEC_ID_BYTES; i++) {
		all_zero = all_zero && id[i] == 0x00;
		all_ones = all_ones && id[i] == 0xff;
	}
	id[BFLB_ISP_JEDEC_VALID_POS] = all_zero || all_ones ? 0 : BFLB_ISP_JEDEC_VALID;
	reply_data(s, id, sizeof(id));
}

static void cmd_erase(struct stub *s, const uint8_t *payload, uint32_t len)
{
	uint32_t start = bflb_isp_get_u32(payload);
	uint32_t end = bflb_isp_get_u32(payload + BFLB_ISP_WORD_SIZE);
	uint32_t sector = s->pf->flash_sector_size(s->pf->ctx);
	if (end < start || sector == 0) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_ERASE_PARA);
		return;
	}
	for (uint32_t addr = start - start % sector; addr <= end; addr += sector) {
		if (s->pf->flash_erase_sector(s->pf->ctx, addr) != STUB_OK) {
			reply_fail(s, BFLB_ISP_ERR_FLASH_ERASE);
			return;
		}
		if (end - addr >= sector)
			reply_pending(s);
		else
			break;
	}
	reply_ok(s);
}

static void cmd_chip_erase(struct stub *s, const uint8_t *payload, uint32_t len)
{
	if (s->pf->flash_chip_erase(s->pf->ctx) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_ERASE);
		return;
	}
	reply_ok(s);
}

static void cmd_write(struct stub *s, const uint8_t *payload, uint32_t len)
{
	uint32_t addr = bflb_isp_get_u32(payload);
	if (s->pf->flash_program(s->pf->ctx, addr, payload + BFLB_ISP_WORD_SIZE, len - BFLB_ISP_WORD_SIZE) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_WRITE);
		return;
	}
	reply_ok(s);
}

static void cmd_write_check(struct stub *s, const uint8_t *payload, uint32_t len)
{
	reply_ok(s);
}

typedef enum stub_result (*stub_reader)(void *ctx, uint32_t addr, uint8_t *data, uint32_t len);

static struct bflb_isp_addr_len get_addr_len(const uint8_t *payload)
{
	struct bflb_isp_addr_len r = {
		.addr = bflb_isp_get_u32(payload),
		.len = bflb_isp_get_u32(payload + BFLB_ISP_WORD_SIZE),
	};
	return r;
}

static void stream_read(struct stub *s, stub_reader read, struct bflb_isp_addr_len r, enum bflb_isp_err err)
{
	if (r.len > STUB_MAX_PAYLOAD) {
		reply_fail(s, BFLB_ISP_ERR_CMD_LEN);
		return;
	}
	if (read(s->pf->ctx, r.addr, s->payload, r.len) != STUB_OK) {
		reply_fail(s, err);
		return;
	}
	reply_data(s, s->payload, r.len);
}

static void cmd_read(struct stub *s, const uint8_t *payload, uint32_t len)
{
	stream_read(s, s->pf->flash_read, get_addr_len(payload), BFLB_ISP_ERR_FLASH_INIT);
}

static void cmd_xip_read(struct stub *s, const uint8_t *payload, uint32_t len)
{
	stream_read(s, s->pf->xip_read, get_addr_len(payload), BFLB_ISP_ERR_FLASH_INIT);
}

static void cmd_mem_read(struct stub *s, const uint8_t *payload, uint32_t len)
{
	stream_read(s, s->pf->mem_read, get_addr_len(payload), BFLB_ISP_ERR_MEMORY_READ_ADDR);
}

static void reply_sha(struct stub *s, stub_reader read, struct bflb_isp_addr_len r)
{
	struct sha256 h;
	sha256_init(&h);
	for (uint32_t done = 0; done < r.len; ) {
		uint32_t n = r.len - done < STUB_IO_CHUNK ? r.len - done : STUB_IO_CHUNK;
		if (read(s->pf->ctx, r.addr + done, s->io, n) != STUB_OK) {
			reply_fail(s, BFLB_ISP_ERR_FLASH_INIT);
			return;
		}
		sha256_update(&h, s->io, n);
		done += n;
	}
	uint8_t digest[SHA256_DIGEST_SIZE];
	sha256_final(&h, digest);
	reply_data(s, digest, sizeof(digest));
}

static void cmd_read_sha(struct stub *s, const uint8_t *payload, uint32_t len)
{
	reply_sha(s, s->pf->flash_read, get_addr_len(payload));
}

static void cmd_xip_read_sha(struct stub *s, const uint8_t *payload, uint32_t len)
{
	reply_sha(s, s->pf->xip_read, get_addr_len(payload));
}

static void cmd_xip_start(struct stub *s, const uint8_t *payload, uint32_t len)
{
	if (s->pf->xip_enter(s->pf->ctx) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_INIT);
		return;
	}
	reply_ok(s);
}

static void cmd_xip_finish(struct stub *s, const uint8_t *payload, uint32_t len)
{
	if (s->pf->xip_exit(s->pf->ctx) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_INIT);
		return;
	}
	reply_ok(s);
}

static void cmd_read_status(struct stub *s, const uint8_t *payload, uint32_t len)
{
	uint32_t cmd = bflb_isp_get_u32(payload);
	uint32_t n = bflb_isp_get_u32(payload + BFLB_ISP_WORD_SIZE);
	uint8_t value[BFLB_ISP_STATUS_REG_MAX_LEN] = {0};
	if (cmd > UINT8_MAX || n == 0 || n > BFLB_ISP_STATUS_REG_MAX_LEN) {
		reply_fail(s, BFLB_ISP_ERR_CMD_LEN);
		return;
	}
	if (s->pf->flash_read_status(s->pf->ctx, cmd, value, n) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_READ_STATUS_REG);
		return;
	}
	reply_data(s, value, n);
}

static void cmd_write_status(struct stub *s, const uint8_t *payload, uint32_t len)
{
	uint32_t cmd = bflb_isp_get_u32(payload);
	uint32_t n = bflb_isp_get_u32(payload + BFLB_ISP_WORD_SIZE);
	const uint8_t *value = payload + 2 * BFLB_ISP_WORD_SIZE;
	if (cmd > UINT8_MAX || n == 0 || n > BFLB_ISP_STATUS_REG_MAX_LEN) {
		reply_fail(s, BFLB_ISP_ERR_CMD_LEN);
		return;
	}
	if (s->pf->flash_write_status(s->pf->ctx, cmd, value, n) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_FLASH_WRITE_STATUS_REG);
		return;
	}
	reply_ok(s);
}

static void cmd_read_mac(struct stub *s, const uint8_t *payload, uint32_t len)
{
	uint8_t out[BFLB_ISP_MAC_SIZE + BFLB_ISP_CRC32_SIZE];
	if (s->pf->read_mac(s->pf->ctx, out) != STUB_OK) {
		reply_fail(s, BFLB_ISP_ERR_EFUSE_READ_MAC);
		return;
	}
	bflb_isp_put_u32(out + BFLB_ISP_MAC_SIZE, crc32_ieee(out, BFLB_ISP_MAC_SIZE));
	reply_data(s, out, sizeof(out));
}

static const struct stub_cmd stub_cmds[] = {
	{ BFLB_ISP_CMD_GET_BOOT_INFO, 0, 0, cmd_get_boot_info },
	{ BFLB_ISP_CMD_RESET, 0, 0, cmd_reset },
	{ BFLB_ISP_CMD_FLASH_SET_PARA, BFLB_ISP_SET_PARA_PIN_SIZE,
		BFLB_ISP_SET_PARA_PIN_SIZE + BFLB_ISP_SFLASH_CFG_SIZE, cmd_set_para },
	{ BFLB_ISP_CMD_FLASH_READ_JEDEC_ID, 0, 0, cmd_jedec_id },
	{ BFLB_ISP_CMD_FLASH_ERASE, BFLB_ISP_ERASE_RANGE_SIZE, BFLB_ISP_ERASE_RANGE_SIZE, cmd_erase },
	{ BFLB_ISP_CMD_FLASH_CHIP_ERASE, 0, 0, cmd_chip_erase },
	{ BFLB_ISP_CMD_FLASH_WRITE, BFLB_ISP_WORD_SIZE + 1, STUB_MAX_PAYLOAD, cmd_write },
	{ BFLB_ISP_CMD_FLASH_WRITE_CHECK, 0, 0, cmd_write_check },
	{ BFLB_ISP_CMD_FLASH_READ, BFLB_ISP_ADDR_LEN_SIZE, BFLB_ISP_ADDR_LEN_SIZE, cmd_read },
	{ BFLB_ISP_CMD_FLASH_READ_SHA, BFLB_ISP_ADDR_LEN_SIZE, BFLB_ISP_ADDR_LEN_SIZE, cmd_read_sha },
	{ BFLB_ISP_CMD_FLASH_XIP_READ_START, 0, 0, cmd_xip_start },
	{ BFLB_ISP_CMD_FLASH_XIP_READ, BFLB_ISP_ADDR_LEN_SIZE, BFLB_ISP_ADDR_LEN_SIZE, cmd_xip_read },
	{ BFLB_ISP_CMD_FLASH_XIP_READ_SHA, BFLB_ISP_ADDR_LEN_SIZE, BFLB_ISP_ADDR_LEN_SIZE, cmd_xip_read_sha },
	{ BFLB_ISP_CMD_FLASH_XIP_READ_FINISH, 0, 0, cmd_xip_finish },
	{ BFLB_ISP_CMD_FLASH_READ_STATUS_REG, BFLB_ISP_STATUS_READ_SIZE, BFLB_ISP_STATUS_READ_SIZE, cmd_read_status },
	{ BFLB_ISP_CMD_FLASH_WRITE_STATUS_REG, BFLB_ISP_STATUS_WRITE_SIZE, BFLB_ISP_STATUS_WRITE_SIZE,
		cmd_write_status },
	{ BFLB_ISP_CMD_EFUSE_READ_MAC, 0, 0, cmd_read_mac },
	{ BFLB_ISP_CMD_MEM_READ, BFLB_ISP_ADDR_LEN_SIZE, BFLB_ISP_ADDR_LEN_SIZE, cmd_mem_read },
};

#define STUB_CMD_COUNT (sizeof(stub_cmds) / sizeof(stub_cmds[0]))

static const struct stub_cmd *find_cmd(uint8_t id)
{
	for (uint32_t i = 0; i < STUB_CMD_COUNT; i++)
		if (stub_cmds[i].id == id)
			return &stub_cmds[i];
	return 0;
}

void stub_init(struct stub *s, const struct stub_platform *pf)
{
	s->pf = pf;
	s->state = STUB_RX_HANDSHAKE;
	s->sync_count = 0;
	s->header_len = 0;
	s->reset_requested = false;
}

static void dispatch(struct stub *s)
{
	uint8_t id = s->header[BFLB_ISP_HDR_CMD];
	uint8_t checksum = s->header[BFLB_ISP_HDR_CHECKSUM];
	uint32_t len = s->payload_len;
	if (checksum != 0) {
		uint8_t sum = bflb_isp_checksum(s->header + BFLB_ISP_HDR_LEN_LO, 2) + bflb_isp_checksum(s->payload, len);
		if (sum != checksum) {
			reply_fail(s, BFLB_ISP_ERR_CMD_CRC);
			return;
		}
	}
	const struct stub_cmd *cmd = find_cmd(id);
	if (!cmd) {
		reply_fail(s, BFLB_ISP_ERR_CMD_ID);
		return;
	}
	if (len < cmd->min_len || len > cmd->max_len) {
		reply_fail(s, BFLB_ISP_ERR_CMD_LEN);
		return;
	}
	cmd->handler(s, s->payload, len);
	if (s->reset_requested)
		s->pf->reset(s->pf->ctx);
}

static void begin_frame(struct stub *s)
{
	s->payload_len = bflb_isp_get_u16(s->header + BFLB_ISP_HDR_LEN_LO);
	s->payload_got = 0;
	if (s->payload_len > STUB_MAX_PAYLOAD) {
		reply_fail(s, BFLB_ISP_ERR_CMD_LEN);
		s->state = s->payload_len ? STUB_RX_DISCARD : STUB_RX_FRAME_START;
		return;
	}
	if (s->payload_len == 0) {
		dispatch(s);
		s->state = STUB_RX_FRAME_START;
		return;
	}
	s->state = STUB_RX_PAYLOAD;
}

static void feed_sync(struct stub *s, uint8_t b)
{
	if (b != BFLB_ISP_SYNC_BYTE) {
		s->sync_count = 0;
		return;
	}
	if (++s->sync_count == BFLB_ISP_SYNC_LEN) {
		reply_ok(s);
		s->state = STUB_RX_FRAME_START;
	}
}

void stub_feed(struct stub *s, const uint8_t *data, uint32_t len)
{
	for (uint32_t i = 0; i < len; i++) {
		uint8_t b = data[i];
		switch (s->state) {
		case STUB_RX_HANDSHAKE:
			feed_sync(s, b);
			break;
		case STUB_RX_FRAME_START:
			if (b == BFLB_ISP_SYNC_BYTE) {
				s->sync_count = s->sync_count >= BFLB_ISP_SYNC_LEN ? s->sync_count : s->sync_count + 1;
				if (s->sync_count == BFLB_ISP_SYNC_LEN)
					reply_ok(s);
				break;
			}
			s->sync_count = 0;
			s->header[0] = b;
			s->header_len = 1;
			s->state = STUB_RX_HEADER;
			break;
		case STUB_RX_HEADER:
			s->header[s->header_len++] = b;
			if (s->header_len == BFLB_ISP_HDR_SIZE)
				begin_frame(s);
			break;
		case STUB_RX_PAYLOAD:
			s->payload[s->payload_got++] = b;
			if (s->payload_got == s->payload_len) {
				dispatch(s);
				s->state = STUB_RX_FRAME_START;
			}
			break;
		case STUB_RX_DISCARD:
			if (++s->payload_got == s->payload_len)
				s->state = STUB_RX_FRAME_START;
			break;
		}
	}
}
