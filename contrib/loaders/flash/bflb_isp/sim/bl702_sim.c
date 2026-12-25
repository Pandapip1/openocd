// SPDX-License-Identifier: GPL-2.0-or-later

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bl702_sim.h"
#include "../stub/bl702.h"
#include "../stub/stub_runtime.h"
#include "../stub/usb_cdc.h"

#define ROM_IDLE_TO_HANDSHAKE_MS	2500
#define ROM_LOAD_WINDOW_SIZE		(BL702_ITCM_SIZE + BL702_DTCM_SIZE + BL702_OCRAM_SIZE)
#define ROM_MAX_FRAME_PAYLOAD		0x2404
#define ROM_BOOT_HEADER_SIZE		176
#define ROM_SEG_HEADER_SIZE		16
#define ROM_SEG_DEST			0
#define ROM_SEG_LEN			4
#define ROM_MEM_WRITE_SIZE		8
#define ROM_GLB_SWRST_CFG		0x40000018u
#define ROM_GLB_SWRST_CPU_RESET		2u
#define ROM_HBN_RSV0			0x4000f100u
#define ROM_HBN_RSV1			0x4000f104u
#define ROM_HBN_MAGIC			0x4e424845u

#define NOR_PAGE_SIZE			256
#define NOR_SECTOR_SIZE			4096
#define NOR_CMD_RDSR			0x05
#define NOR_CMD_RDCR			0x15
#define NOR_CMD_RDSR2			0x35
#define NOR_CMD_WRSR			0x01
#define NOR_SR_BP_POS			2
#define NOR_SR_BP_MASK			0x0fu
#define NOR_SR_WRITABLE_MASK		0xfcu
#define NOR_JEDEC_ID_CMD		0x9f

#define EF_DEV_INFO_INTERNAL_FLASH	(1u << BL702_DEV_INFO_FLASH_CFG_POS)

#define STUB_STEP_LIMIT			10000000u
#define BL702_USB_SIZE			0x800u
#define USB_EP_CONFIG_STRIDE		4u
#define STUB_IDLE_STEPS			4

static const uint8_t rom_boot_info[BFLB_ISP_BOOT_INFO_SIZE] = {
	0x01, 0x00, 0x02, 0x07, 0x00, 0x00, 0x00, 0x00, 0x93, 0x1d, 0x04, 0x00,
	0x2d, 0x00, 0x04, 0x04, 0x00, 0x00, 0xab, 0xd2, 0x12, 0x10, 0x17, 0xa8,
};

enum sim_mode {
	SIM_ROM_HANDSHAKE,
	SIM_ROM_COMMAND,
	SIM_STUB,
	SIM_HALTED,
};

struct bytes {
	uint8_t *data;
	uint32_t len;
	uint32_t cap;
};

struct packet {
	uint8_t data[USB_FS_MAX_PACKET];
	uint32_t len;
};

struct ep_model {
	uint32_t config;
	bool armed;
	uint8_t fifo[USB_FS_MAX_PACKET];
	uint32_t len;
	uint32_t pos;
};

struct bl702_sim {
	struct bl702_sim_config cfg;
	enum sim_mode mode;
	uint32_t idle_ms;
	struct bytes rom_rx;
	struct bytes host_in;
	struct bytes host_in_transfer;
	struct packet *host_out;
	uint32_t host_out_len;
	uint32_t host_out_cap;
	uint8_t *flash;
	uint8_t sr;
	uint8_t cr;
	bool xip;
	uint8_t sram[ROM_LOAD_WINDOW_SIZE];
	uint8_t boot_header[ROM_BOOT_HEADER_SIZE];
	bool have_boot_header;
	uint32_t seg_dest;
	uint32_t seg_len;
	uint32_t seg_got;
	uint32_t hbn_rsv0;
	uint32_t hbn_rsv1;
	uint32_t usb_config;
	uint32_t int_sts;
	struct ep_model ep[4];
	struct stub_runtime *rt;
	bool reset_pending;
	uint64_t usb_moves;
};

static struct bl702_sim *current;
static jmp_buf *stub_cpu;

static void bytes_push(struct bytes *b, const uint8_t *data, uint32_t len)
{
	if (b->len + len > b->cap) {
		uint32_t cap = b->cap ? b->cap : 256;
		while (cap < b->len + len)
			cap *= 2;
		b->data = realloc(b->data, cap);
		b->cap = cap;
	}
	memcpy(b->data + b->len, data, len);
	b->len += len;
}

static void bytes_drop(struct bytes *b, uint32_t n)
{
	memmove(b->data, b->data + n, b->len - n);
	b->len -= n;
}

static void halt(struct bl702_sim *sim, const char *msg)
{
	if (sim->mode == SIM_HALTED)
		return;
	sim->mode = SIM_HALTED;
	if (sim->cfg.report)
		sim->cfg.report(sim->cfg.report_ctx, msg);
	if (stub_cpu)
		longjmp(*stub_cpu, 1);
}

uint8_t bl702_sim_initial_flash_byte(uint32_t addr)
{
	return (uint8_t)(addr ^ (addr >> 8) ^ (addr >> 16) ^ 0xa5);
}

void bl702_sim_default_config(struct bl702_sim_config *cfg, const uint8_t *stub_image, uint32_t stub_image_len)
{
	static const uint8_t jedec[BFLB_ISP_JEDEC_ID_SIZE] = { 0xc2, 0x20, 0x13, 0x00 };
	static const uint8_t mac[BFLB_ISP_MAC_SIZE] = { 0xa8, 0x17, 0x10, 0x12, 0xd2, 0xab, 0x00, 0x00 };
	memset(cfg, 0, sizeof(*cfg));
	cfg->flash_size = 512 * 1024;
	memcpy(cfg->jedec_id, jedec, sizeof(jedec));
	memcpy(cfg->mac, mac, sizeof(mac));
	cfg->host_sends_zlp = true;
	cfg->stub_image = stub_image;
	cfg->stub_image_len = stub_image_len;
}

struct bl702_sim *bl702_sim_new(const struct bl702_sim_config *cfg)
{
	struct bl702_sim *sim = calloc(1, sizeof(*sim));
	sim->cfg = *cfg;
	sim->mode = SIM_ROM_HANDSHAKE;
	sim->flash = malloc(cfg->flash_size);
	for (uint32_t i = 0; i < cfg->flash_size; i++)
		sim->flash[i] = bl702_sim_initial_flash_byte(i);
	return sim;
}

void bl702_sim_free(struct bl702_sim *sim)
{
	if (!sim)
		return;
	free(sim->rom_rx.data);
	free(sim->host_in.data);
	free(sim->host_in_transfer.data);
	free(sim->host_out);
	free(sim->flash);
	free(sim->rt);
	free(sim);
}

bool bl702_sim_halted(const struct bl702_sim *sim)
{
	return sim->mode == SIM_HALTED;
}

bool bl702_sim_flash_peek(const struct bl702_sim *sim, uint32_t addr, uint8_t *data, uint32_t len)
{
	if (addr >= sim->cfg.flash_size || len > sim->cfg.flash_size - addr)
		return false;
	memcpy(data, sim->flash + addr, len);
	return true;
}

static void rom_reply(struct bl702_sim *sim, const char *token)
{
	bytes_push(&sim->host_in, (const uint8_t *)token, BFLB_ISP_REPLY_TOKEN_LEN);
}

static void rom_reply_fail(struct bl702_sim *sim, enum bflb_isp_err err)
{
	uint8_t code[BFLB_ISP_REPLY_ERR_SIZE];
	bflb_isp_put_u16(code, err);
	rom_reply(sim, BFLB_ISP_REPLY_FAIL);
	bytes_push(&sim->host_in, code, sizeof(code));
}

static void rom_reply_data(struct bl702_sim *sim, const uint8_t *data, uint32_t len)
{
	uint8_t n[BFLB_ISP_REPLY_LEN_SIZE];
	bflb_isp_put_u16(n, len);
	rom_reply(sim, BFLB_ISP_REPLY_OK);
	bytes_push(&sim->host_in, n, sizeof(n));
	bytes_push(&sim->host_in, data, len);
}

static void usb_reset(struct bl702_sim *sim)
{
	memset(sim->ep, 0, sizeof(sim->ep));
	sim->int_sts = 0;
	sim->usb_config = 0;
}

static void chip_reset(struct bl702_sim *sim)
{
	sim->mode = SIM_ROM_HANDSHAKE;
	sim->rom_rx.len = 0;
	sim->idle_ms = 0;
	sim->have_boot_header = false;
	sim->seg_len = 0;
	sim->seg_got = 0;
	sim->xip = false;
	free(sim->rt);
	sim->rt = NULL;
	usb_reset(sim);
}

static void start_stub(struct bl702_sim *sim)
{
	if (sim->seg_dest != BL702_ITCM_BASE || sim->seg_got != sim->seg_len ||
			sim->seg_len != sim->cfg.stub_image_len ||
			memcmp(sim->sram, sim->cfg.stub_image, sim->seg_len) != 0) {
		halt(sim, "bl702 sim: the image the ROM ran is not the stub built from this source");
		return;
	}
	if (sim->hbn_rsv0 != ROM_HBN_MAGIC || sim->hbn_rsv1 != BL702_ITCM_BASE) {
		halt(sim, "bl702 sim: CPU reset without the HBN wake-up entry set to the loaded image");
		return;
	}
	sim->mode = SIM_STUB;
	usb_reset(sim);
	sim->rt = calloc(1, sizeof(*sim->rt));
	jmp_buf cpu;
	current = sim;
	stub_cpu = &cpu;
	if (!setjmp(cpu))
		stub_runtime_init(sim->rt);
	stub_cpu = NULL;
	current = NULL;
}

static void rom_mem_write(struct bl702_sim *sim, uint32_t addr, uint32_t value)
{
	if (addr == ROM_HBN_RSV0)
		sim->hbn_rsv0 = value;
	else if (addr == ROM_HBN_RSV1)
		sim->hbn_rsv1 = value;
	rom_reply(sim, BFLB_ISP_REPLY_OK);
	if (addr == ROM_GLB_SWRST_CFG && value == ROM_GLB_SWRST_CPU_RESET)
		start_stub(sim);
}

static void rom_command(struct bl702_sim *sim, const uint8_t *frame, uint32_t payload_len)
{
	const uint8_t *payload = frame + BFLB_ISP_HDR_SIZE;
	uint8_t checksum = frame[BFLB_ISP_HDR_CHECKSUM];
	if (checksum != 0 && bflb_isp_checksum(frame + BFLB_ISP_HDR_LEN_LO, 2 + payload_len) != checksum) {
		rom_reply_fail(sim, BFLB_ISP_ERR_CMD_CRC);
		return;
	}
	switch (frame[BFLB_ISP_HDR_CMD]) {
	case BFLB_ISP_CMD_GET_BOOT_INFO:
		rom_reply_data(sim, rom_boot_info, sizeof(rom_boot_info));
		return;
	case BFLB_ISP_CMD_LOAD_BOOT_HEADER:
		if (payload_len != ROM_BOOT_HEADER_SIZE)
			break;
		memcpy(sim->boot_header, payload, ROM_BOOT_HEADER_SIZE);
		sim->have_boot_header = true;
		rom_reply(sim, BFLB_ISP_REPLY_OK);
		return;
	case BFLB_ISP_CMD_LOAD_SEG_HEADER:
		if (payload_len != ROM_SEG_HEADER_SIZE || !sim->have_boot_header)
			break;
		sim->seg_dest = bflb_isp_get_u32(payload + ROM_SEG_DEST);
		sim->seg_len = bflb_isp_get_u32(payload + ROM_SEG_LEN);
		sim->seg_got = 0;
		if (sim->seg_dest != BL702_ITCM_BASE || sim->seg_len > ROM_LOAD_WINDOW_SIZE)
			break;
		rom_reply_data(sim, payload, ROM_SEG_HEADER_SIZE);
		return;
	case BFLB_ISP_CMD_LOAD_SEG_DATA:
		if (sim->seg_got + payload_len > sim->seg_len)
			break;
		memcpy(sim->sram + sim->seg_got, payload, payload_len);
		sim->seg_got += payload_len;
		rom_reply(sim, BFLB_ISP_REPLY_OK);
		return;
	case BFLB_ISP_CMD_CHECK_IMAGE:
		if (sim->seg_got != sim->seg_len)
			break;
		rom_reply(sim, BFLB_ISP_REPLY_OK);
		return;
	case BFLB_ISP_CMD_MEM_WRITE:
		if (payload_len != ROM_MEM_WRITE_SIZE)
			break;
		rom_mem_write(sim, bflb_isp_get_u32(payload), bflb_isp_get_u32(payload + BFLB_ISP_WORD_SIZE));
		return;
	default:
		rom_reply_fail(sim, BFLB_ISP_ERR_CMD_ID);
		return;
	}
	rom_reply_fail(sim, BFLB_ISP_ERR_CMD_LEN);
}

static uint32_t frame_payload_len(const struct bytes *rx)
{
	return bflb_isp_get_u16(rx->data + BFLB_ISP_HDR_LEN_LO);
}

static void rom_on_packet(struct bl702_sim *sim, const uint8_t *data, uint32_t len)
{
	sim->idle_ms = 0;
	bytes_push(&sim->rom_rx, data, len);
	if (sim->mode == SIM_ROM_HANDSHAKE) {
		while (sim->rom_rx.len >= BFLB_ISP_SYNC_LEN) {
			bool sync = true;
			for (uint32_t i = 0; i < BFLB_ISP_SYNC_LEN; i++)
				sync = sync && sim->rom_rx.data[i] == BFLB_ISP_SYNC_BYTE;
			if (sync) {
				bytes_drop(&sim->rom_rx, BFLB_ISP_SYNC_LEN);
				rom_reply(sim, BFLB_ISP_REPLY_OK);
				sim->mode = SIM_ROM_COMMAND;
				return;
			}
			uint32_t frame = BFLB_ISP_HDR_SIZE + frame_payload_len(&sim->rom_rx);
			if (sim->rom_rx.len < frame)
				return;
			bytes_drop(&sim->rom_rx, frame);
		}
		return;
	}
	while (sim->mode == SIM_ROM_COMMAND && sim->rom_rx.len >= BFLB_ISP_HDR_SIZE) {
		uint32_t payload_len = frame_payload_len(&sim->rom_rx);
		if (payload_len > ROM_MAX_FRAME_PAYLOAD) {
			sim->rom_rx.len = 0;
			rom_reply_fail(sim, BFLB_ISP_ERR_CMD_LEN);
			return;
		}
		uint32_t frame = BFLB_ISP_HDR_SIZE + payload_len;
		if (sim->rom_rx.len < frame)
			return;
		uint8_t *copy = malloc(frame);
		memcpy(copy, sim->rom_rx.data, frame);
		bytes_drop(&sim->rom_rx, frame);
		rom_command(sim, copy, payload_len);
		free(copy);
	}
}

static void host_out_push(struct bl702_sim *sim, const uint8_t *data, uint32_t len)
{
	if (sim->host_out_len == sim->host_out_cap) {
		sim->host_out_cap = sim->host_out_cap ? 2 * sim->host_out_cap : 64;
		sim->host_out = realloc(sim->host_out, sim->host_out_cap * sizeof(*sim->host_out));
	}
	struct packet *p = &sim->host_out[sim->host_out_len++];
	memcpy(p->data, data, len);
	p->len = len;
}

static bool ep_armed(const struct ep_model *ep)
{
	return ep->armed;
}

static void ep_complete(struct ep_model *ep)
{
	ep->armed = false;
}

static bool usb_pump(struct bl702_sim *sim)
{
	bool moved = false;
	struct ep_model *out = &sim->ep[1];
	if (sim->host_out_len && ep_armed(out) && out->pos == out->len &&
			!(sim->int_sts & (1u << BL702_USB_INT_EP1_DONE))) {
		struct packet p = sim->host_out[0];
		memmove(sim->host_out, sim->host_out + 1, (sim->host_out_len - 1) * sizeof(*sim->host_out));
		sim->host_out_len--;
		memcpy(out->fifo, p.data, p.len);
		out->len = p.len;
		out->pos = 0;
		ep_complete(out);
		sim->int_sts |= 1u << BL702_USB_INT_EP1_DONE;
		sim->usb_moves++;
		moved = true;
	}
	struct ep_model *in = &sim->ep[2];
	if (ep_armed(in)) {
		bytes_push(&sim->host_in_transfer, in->fifo, in->len);
		if (in->len < USB_FS_MAX_PACKET) {
			bytes_push(&sim->host_in, sim->host_in_transfer.data, sim->host_in_transfer.len);
			sim->host_in_transfer.len = 0;
		}
		in->len = 0;
		ep_complete(in);
		sim->usb_moves++;
		moved = true;
	}
	return moved;
}

struct stub_progress {
	uint64_t usb_moves;
	uint32_t rx_head;
	uint32_t rx_tail;
	uint32_t tx_head;
	uint32_t tx_tail;
	uint32_t host_in;
};

static struct stub_progress progress(const struct bl702_sim *sim)
{
	const struct usb_cdc *u = &sim->rt->usb;
	struct stub_progress p = {
		.usb_moves = sim->usb_moves,
		.rx_head = u->rx_head,
		.rx_tail = u->rx_tail,
		.tx_head = u->tx_head,
		.tx_tail = u->tx_tail,
		.host_in = sim->host_in.len + sim->host_in_transfer.len,
	};
	return p;
}

static bool same_progress(struct stub_progress a, struct stub_progress b)
{
	return a.usb_moves == b.usb_moves && a.rx_head == b.rx_head && a.rx_tail == b.rx_tail &&
		a.tx_head == b.tx_head && a.tx_tail == b.tx_tail && a.host_in == b.host_in;
}

static void stub_steps(struct bl702_sim *sim)
{
	uint32_t idle = 0;
	for (uint32_t i = 0; sim->mode == SIM_STUB && idle < STUB_IDLE_STEPS; i++) {
		if (i == STUB_STEP_LIMIT) {
			halt(sim, "bl702 sim: the stub did not go idle");
			break;
		}
		struct stub_progress before = progress(sim);
		usb_pump(sim);
		stub_runtime_step(sim->rt);
		usb_pump(sim);
		if (sim->reset_pending) {
			sim->reset_pending = false;
			chip_reset(sim);
			break;
		}
		struct stub_progress after = progress(sim);
		idle = same_progress(before, after) ? idle + 1 : 0;
	}
}

static void run_stub(struct bl702_sim *sim)
{
	jmp_buf cpu;
	current = sim;
	stub_cpu = &cpu;
	if (!setjmp(cpu))
		stub_steps(sim);
	stub_cpu = NULL;
	current = NULL;
}

static void deliver(struct bl702_sim *sim, const uint8_t *data, uint32_t len)
{
	if (sim->mode == SIM_STUB)
		host_out_push(sim, data, len);
	else if (sim->mode != SIM_HALTED && len)
		rom_on_packet(sim, data, len);
}

void bl702_sim_host_write(struct bl702_sim *sim, const uint8_t *data, uint32_t len)
{
	uint32_t done = 0;
	while (done < len) {
		uint32_t n = len - done < USB_FS_MAX_PACKET ? len - done : USB_FS_MAX_PACKET;
		deliver(sim, data + done, n);
		done += n;
	}
	if (len && len % USB_FS_MAX_PACKET == 0 && sim->cfg.host_sends_zlp)
		deliver(sim, data, 0);
	if (sim->mode == SIM_STUB)
		run_stub(sim);
}

uint32_t bl702_sim_host_read(struct bl702_sim *sim, uint8_t *data, uint32_t cap)
{
	if (sim->mode == SIM_STUB)
		run_stub(sim);
	uint32_t n = sim->host_in.len < cap ? sim->host_in.len : cap;
	memcpy(data, sim->host_in.data, n);
	bytes_drop(&sim->host_in, n);
	return n;
}

void bl702_sim_advance_ms(struct bl702_sim *sim, uint32_t ms)
{
	if (sim->mode != SIM_ROM_COMMAND)
		return;
	sim->idle_ms += ms;
	if (sim->idle_ms >= ROM_IDLE_TO_HANDSHAKE_MS) {
		sim->mode = SIM_ROM_HANDSHAKE;
		sim->rom_rx.len = 0;
	}
}

static uint32_t usb_reg_read(struct bl702_sim *sim, uint32_t addr)
{
	usb_pump(sim);
	switch (addr) {
	case BL702_USB_CONFIG:
		return sim->usb_config;
	case BL702_USB_INT_STS:
		return sim->int_sts;
	case BL702_USB_EP1_CONFIG:
	case BL702_USB_EP2_CONFIG:
	case BL702_USB_EP3_CONFIG: {
		struct ep_model *ep = &sim->ep[1 + (addr - BL702_USB_EP1_CONFIG) / USB_EP_CONFIG_STRIDE];
		return ep->config | (ep_armed(ep) ? 1u << BL702_USB_STS_EPX_RDY_POS : 0);
	}
	case BL702_USB_EP0_FIFO_STATUS:
		return 0;
	case BL702_USB_EP1_FIFO_STATUS:
		return (sim->ep[1].len - sim->ep[1].pos) << BL702_USB_EP1_RX_FIFO_CNT_POS;
	case BL702_USB_EP1_RX_FIFO_RDATA:
		if (sim->ep[1].pos == sim->ep[1].len) {
			halt(sim, "bl702 sim: stub read past the EP1 OUT FIFO");
			return 0;
		}
		return sim->ep[1].fifo[sim->ep[1].pos++];
	default:
		halt(sim, "bl702 sim: stub read an unmodelled USB register");
		return 0;
	}
}

static void usb_reg_write(struct bl702_sim *sim, uint32_t addr, uint32_t value)
{
	switch (addr) {
	case BL702_USB_CONFIG:
		sim->usb_config = value;
		return;
	case BL702_USB_INT_CLEAR:
		sim->int_sts &= ~value;
		return;
	case BL702_USB_EP1_CONFIG:
	case BL702_USB_EP2_CONFIG:
	case BL702_USB_EP3_CONFIG: {
		struct ep_model *ep = &sim->ep[1 + (addr - BL702_USB_EP1_CONFIG) / USB_EP_CONFIG_STRIDE];
		if (value & (1u << BL702_USB_CR_EPX_RDY_POS)) {
			if (ep_armed(ep)) {
				halt(sim, "bl702 sim: stub set an endpoint ready while its ready status was set");
				return;
			}
			ep->armed = true;
		}
		ep->config = value & ~((1u << BL702_USB_CR_EPX_RDY_POS) | (1u << BL702_USB_STS_EPX_RDY_POS));
		return;
	}
	case BL702_USB_EP2_TX_FIFO_WDATA:
		if (ep_armed(&sim->ep[2])) {
			halt(sim, "bl702 sim: stub wrote the EP2 IN FIFO while its ready status was set");
			return;
		}
		if (sim->ep[2].len == USB_FS_MAX_PACKET) {
			halt(sim, "bl702 sim: stub overfilled the EP2 IN FIFO");
			return;
		}
		sim->ep[2].fifo[sim->ep[2].len++] = value;
		return;
	default:
		halt(sim, "bl702 sim: stub wrote an unmodelled USB register");
	}
}

static uint32_t zero_bits_mac(const uint8_t *mac)
{
	uint32_t n = 0;
	for (unsigned int i = 0; i < BFLB_ISP_MAC_SIZE; i++)
		for (unsigned int b = 0; b < 8; b++)
			n += !((mac[i] >> b) & 1);
	return n & BL702_EF_MAC_PARITY_MASK;
}

static uint32_t ef_read(struct bl702_sim *sim, uint32_t addr)
{
	switch (addr) {
	case BL702_EF_DATA_0_WIFI_MAC_LOW:
		return bflb_isp_get_u32(sim->cfg.mac);
	case BL702_EF_DATA_0_WIFI_MAC_HIGH:
		return bflb_isp_get_u32(sim->cfg.mac + BFLB_ISP_WORD_SIZE);
	case BL702_EF_DATA_0_KEY_SLOT_5_W2:
		return EF_DEV_INFO_INTERNAL_FLASH | zero_bits_mac(sim->cfg.mac);
	default:
		halt(sim, "bl702 sim: stub read an unmodelled eFuse word");
		return 0;
	}
}

uint32_t hal_read32(uint32_t addr)
{
	struct bl702_sim *sim = current;
	if (addr >= BL702_USB_BASE && addr < BL702_USB_BASE + BL702_USB_SIZE)
		return usb_reg_read(sim, addr);
	if (addr >= BL702_EF_BASE && addr < BL702_EF_BASE + BL702_EF_SIZE)
		return ef_read(sim, addr);
	halt(sim, "bl702 sim: stub read an unmodelled 32-bit address");
	return 0;
}

void hal_write32(uint32_t addr, uint32_t value)
{
	struct bl702_sim *sim = current;
	if (addr >= BL702_EF_BASE && addr < BL702_EF_BASE + BL702_EF_SIZE) {
		halt(sim, "bl702 sim: stub wrote the eFuse block");
		return;
	}
	if (addr >= BL702_USB_BASE && addr < BL702_USB_BASE + BL702_USB_SIZE) {
		usb_reg_write(sim, addr, value);
		return;
	}
	halt(sim, "bl702 sim: stub wrote an unmodelled address");
}

uint8_t hal_read8(uint32_t addr)
{
	struct bl702_sim *sim = current;
	if (addr >= BL702_XIP_BASE && addr - BL702_XIP_BASE < sim->cfg.flash_size) {
		if (!sim->xip)
			halt(sim, "bl702 sim: XIP window read while the flash is not mapped");
		return sim->flash[addr - BL702_XIP_BASE];
	}
	if (addr >= BL702_ITCM_BASE && addr - BL702_ITCM_BASE < BL702_ITCM_SIZE)
		return sim->sram[addr - BL702_ITCM_BASE];
	if ((addr >= BL702_DTCM_BASE && addr - BL702_DTCM_BASE < BL702_DTCM_SIZE) ||
			(addr >= BL702_OCRAM_BASE && addr - BL702_OCRAM_BASE < BL702_OCRAM_SIZE))
		return 0;
	halt(sim, "bl702 sim: stub read an unmodelled byte address");
	return 0;
}

static bool sector_protected(struct bl702_sim *sim, uint32_t addr)
{
	uint32_t bp = (sim->sr >> NOR_SR_BP_POS) & NOR_SR_BP_MASK;
	if (bp == 0)
		return false;
	uint32_t protected_size = (uint32_t)NOR_SECTOR_SIZE << (bp - 1);
	if (protected_size >= sim->cfg.flash_size)
		return true;
	return addr >= sim->cfg.flash_size - protected_size;
}

static bool flash_range_ok(struct bl702_sim *sim, uint32_t addr, uint32_t len)
{
	return addr < sim->cfg.flash_size && len <= sim->cfg.flash_size - addr;
}

static void rom_sf_cfg_init_flash_gpio(uint8_t pin_cfg, uint8_t restore_default)
{
}

static void rom_sflash_init(const struct bl702_sf_ctrl_cfg *cfg)
{
}

static void rom_sflash_get_jedec_id(struct bl702_sflash_cfg *cfg, uint8_t *data)
{
	if (cfg->jedec_id_cmd != NOR_JEDEC_ID_CMD) {
		halt(current, "bl702 sim: JEDEC id read with an unknown command");
		return;
	}
	memcpy(data, current->cfg.jedec_id, BFLB_ISP_JEDEC_ID_SIZE);
}

static int rom_sflash_sector_erase(struct bl702_sflash_cfg *cfg, uint32_t sector)
{
	uint32_t size = cfg->sector_size_kib * 1024u;
	uint32_t addr = sector * size;
	if (size != NOR_SECTOR_SIZE || !flash_range_ok(current, addr, size))
		return 1;
	if (!sector_protected(current, addr))
		memset(current->flash + addr, 0xff, size);
	return 0;
}

static int rom_sflash_chip_erase(struct bl702_sflash_cfg *cfg)
{
	if (((current->sr >> NOR_SR_BP_POS) & NOR_SR_BP_MASK) == 0)
		memset(current->flash, 0xff, current->cfg.flash_size);
	return 0;
}

static int rom_sflash_program(struct bl702_sflash_cfg *cfg, uint8_t io, uint32_t addr, uint8_t *data, uint32_t len)
{
	if (!flash_range_ok(current, addr, len) || cfg->page_size != NOR_PAGE_SIZE)
		return 1;
	for (uint32_t i = 0; i < len; i++)
		if (!sector_protected(current, addr + i))
			current->flash[addr + i] &= data[i];
	return 0;
}

static int rom_sflash_read(struct bl702_sflash_cfg *cfg, uint8_t io, uint8_t cont, uint32_t addr, uint8_t *data,
	uint32_t len)
{
	if (!flash_range_ok(current, addr, len))
		return 1;
	memcpy(data, current->flash + addr, len);
	return 0;
}

static int rom_sflash_read_reg_with_cmd(struct bl702_sflash_cfg *cfg, uint8_t cmd, uint8_t *value, uint8_t len)
{
	for (uint32_t i = 0; i < len; i++) {
		switch (cmd) {
		case NOR_CMD_RDSR:
			value[i] = current->sr;
			break;
		case NOR_CMD_RDCR:
		case NOR_CMD_RDSR2:
			value[i] = current->cr;
			break;
		default:
			return 1;
		}
	}
	return 0;
}

static int rom_sflash_write_reg_with_cmd(struct bl702_sflash_cfg *cfg, uint8_t cmd, uint8_t *value, uint8_t len)
{
	if (cmd != NOR_CMD_WRSR || len == 0)
		return 1;
	current->sr = value[0] & NOR_SR_WRITABLE_MASK;
	if (len > 1)
		current->cr = value[1];
	return 0;
}

static void rom_sflash_cfg_noop(struct bl702_sflash_cfg *cfg)
{
}

static void rom_sf_ctrl_set_flash_image_offset(uint32_t offset)
{
	if (offset != 0)
		halt(current, "bl702 sim: XIP image offset other than 0");
}

static int rom_sflash_set_idbus_cfg(struct bl702_sflash_cfg *cfg, uint8_t io, uint8_t cont, uint32_t addr,
	uint32_t len)
{
	current->xip = true;
	return 0;
}

static void rom_sf_ctrl_set_owner(uint32_t owner)
{
	current->xip = owner != BL702_SF_CTRL_OWNER_SAHB;
}

static void rom_ef_ctrl_load_efuse_r0(void)
{
}

static int rom_glb_sw_system_reset(void)
{
	current->reset_pending = true;
	return 0;
}

uintptr_t hal_rom_api(unsigned int slot)
{
	switch (slot) {
	case BL702_ROM_GLB_SW_SYSTEM_RESET:
		return (uintptr_t)rom_glb_sw_system_reset;
	case BL702_ROM_EF_CTRL_LOAD_EFUSE_R0:
		return (uintptr_t)rom_ef_ctrl_load_efuse_r0;
	case BL702_ROM_SFLASH_INIT:
		return (uintptr_t)rom_sflash_init;
	case BL702_ROM_SFLASH_READ_REG_WITH_CMD:
		return (uintptr_t)rom_sflash_read_reg_with_cmd;
	case BL702_ROM_SFLASH_WRITE_REG_WITH_CMD:
		return (uintptr_t)rom_sflash_write_reg_with_cmd;
	case BL702_ROM_SFLASH_CHIP_ERASE:
		return (uintptr_t)rom_sflash_chip_erase;
	case BL702_ROM_SFLASH_SECTOR_ERASE:
		return (uintptr_t)rom_sflash_sector_erase;
	case BL702_ROM_SFLASH_PROGRAM:
		return (uintptr_t)rom_sflash_program;
	case BL702_ROM_SFLASH_GET_JEDEC_ID:
		return (uintptr_t)rom_sflash_get_jedec_id;
	case BL702_ROM_SFLASH_SET_BURST_WRAP:
	case BL702_ROM_SFLASH_DISABLE_BURST_WRAP:
	case BL702_ROM_SFLASH_RESET_CONTINUE_READ:
		return (uintptr_t)rom_sflash_cfg_noop;
	case BL702_ROM_SFLASH_SET_IDBUS_CFG:
		return (uintptr_t)rom_sflash_set_idbus_cfg;
	case BL702_ROM_SFLASH_READ:
		return (uintptr_t)rom_sflash_read;
	case BL702_ROM_SF_CTRL_SET_OWNER:
		return (uintptr_t)rom_sf_ctrl_set_owner;
	case BL702_ROM_SF_CTRL_SET_FLASH_IMAGE_OFFSET:
		return (uintptr_t)rom_sf_ctrl_set_flash_image_offset;
	case BL702_ROM_SF_CFG_INIT_FLASH_GPIO:
		return (uintptr_t)rom_sf_cfg_init_flash_gpio;
	default: {
		char msg[96];
		snprintf(msg, sizeof(msg), "bl702 sim: stub called unmodelled ROM API slot %u", slot);
		halt(current, msg);
		return 0;
	}
	}
}
