// SPDX-License-Identifier: GPL-2.0-or-later

#include "usb_cdc.h"
#include "bl702.h"

#define CDC_DEFAULT_BAUD	115200u

static bool int_pending(unsigned int bit)
{
	return hal_read32(BL702_USB_INT_STS) & (1u << bit);
}

static void int_clear(unsigned int bit)
{
	hal_write32(BL702_USB_INT_CLEAR, 1u << bit);
}

static void ep0_arm(void)
{
	uint32_t v = hal_read32(BL702_USB_CONFIG);
	v |= (1u << BL702_USB_CR_EP0_SW_RDY_POS) | (1u << BL702_USB_CR_EP0_SW_NACK_OUT_POS) |
		(1u << BL702_USB_CR_EP0_SW_NACK_IN_POS);
	v &= ~(1u << BL702_USB_CR_EP0_SW_STALL_POS);
	hal_write32(BL702_USB_CONFIG, v);
}

static void ep0_stall(void)
{
	hal_write32(BL702_USB_CONFIG, hal_read32(BL702_USB_CONFIG) | (1u << BL702_USB_CR_EP0_SW_STALL_POS));
}

static void ep0_send(const uint8_t *data, uint32_t len)
{
	uint32_t v = hal_read32(BL702_USB_CONFIG);
	v &= ~(BL702_USB_CR_EP0_SW_SIZE_MASK << BL702_USB_CR_EP0_SW_SIZE_POS);
	v |= (len & BL702_USB_CR_EP0_SW_SIZE_MASK) << BL702_USB_CR_EP0_SW_SIZE_POS;
	hal_write32(BL702_USB_CONFIG, v);
	for (uint32_t i = 0; i < len; i++)
		hal_write32(BL702_USB_EP0_TX_FIFO_WDATA, data[i]);
	ep0_arm();
}

static bool epx_free(uint32_t config_reg)
{
	return !(hal_read32(config_reg) & (1u << BL702_USB_STS_EPX_RDY_POS));
}

static void epx_arm(uint32_t config_reg)
{
	uint32_t v = hal_read32(config_reg);
	if (v & (1u << BL702_USB_STS_EPX_RDY_POS))
		return;
	v |= (1u << BL702_USB_CR_EPX_RDY_POS) | (1u << BL702_USB_CR_EPX_NACK_POS);
	v &= ~(1u << BL702_USB_CR_EPX_STALL_POS);
	hal_write32(config_reg, v);
}

static uint32_t rx_count(uint32_t status_reg, unsigned int pos)
{
	return (hal_read32(status_reg) >> pos) & BL702_USB_RX_FIFO_CNT_MASK;
}

static uint32_t ring_used(uint32_t head, uint32_t tail, uint32_t size)
{
	return (head + size - tail) % size;
}

static uint32_t ring_free(uint32_t head, uint32_t tail, uint32_t size)
{
	return size - 1 - ring_used(head, tail, size);
}

void usb_cdc_init(struct usb_cdc *u)
{
	bflb_isp_put_u32(u->line_coding, CDC_DEFAULT_BAUD);
	u->line_coding[4] = 0;
	u->line_coding[5] = 0;
	u->line_coding[CDC_LINE_CODING_DATA_BITS_POS] = CDC_DEFAULT_DATA_BITS;
	u->rx_head = 0;
	u->rx_tail = 0;
	u->tx_head = 0;
	u->tx_tail = 0;
	u->zlp_due = false;
	u->bus_reset = false;
	u->ep0 = USB_EP0_IDLE;
	u->ep0_got = 0;
	epx_arm(BL702_USB_EP1_CONFIG);
}

static void handle_setup(struct usb_cdc *u)
{
	uint8_t setup[USB_SETUP_SIZE] = {0};
	uint32_t n = rx_count(BL702_USB_EP0_FIFO_STATUS, BL702_USB_EP0_RX_FIFO_CNT_POS);
	for (uint32_t i = 0; i < n; i++) {
		uint8_t b = hal_read32(BL702_USB_EP0_RX_FIFO_RDATA);
		if (i < USB_SETUP_SIZE)
			setup[i] = b;
	}
	int_clear(BL702_USB_INT_EP0_SETUP_DONE);
	uint8_t type = setup[USB_SETUP_BM_REQUEST_TYPE];
	uint8_t request = setup[USB_SETUP_B_REQUEST];
	uint32_t length = bflb_isp_get_u16(setup + USB_SETUP_W_LENGTH);
	u->ep0 = USB_EP0_IDLE;
	if (n != USB_SETUP_SIZE) {
		ep0_stall();
		return;
	}
	if (type == USB_REQ_TYPE_CLASS_OUT_IFACE && request == CDC_REQ_SET_LINE_CODING &&
			length == CDC_LINE_CODING_SIZE) {
		u->ep0 = USB_EP0_DATA_OUT;
		u->ep0_got = 0;
		ep0_arm();
		return;
	}
	if (type == USB_REQ_TYPE_CLASS_OUT_IFACE && length == 0 &&
			(request == CDC_REQ_SET_CONTROL_LINE_STATE || request == CDC_REQ_SEND_BREAK)) {
		ep0_send(0, 0);
		return;
	}
	if (type == USB_REQ_TYPE_CLASS_IN_IFACE && request == CDC_REQ_GET_LINE_CODING) {
		ep0_send(u->line_coding, length < CDC_LINE_CODING_SIZE ? length : CDC_LINE_CODING_SIZE);
		u->ep0 = USB_EP0_STATUS_OUT;
		return;
	}
	ep0_stall();
}

static void handle_ep0_out(struct usb_cdc *u)
{
	uint32_t n = rx_count(BL702_USB_EP0_FIFO_STATUS, BL702_USB_EP0_RX_FIFO_CNT_POS);
	for (uint32_t i = 0; i < n; i++) {
		uint8_t b = hal_read32(BL702_USB_EP0_RX_FIFO_RDATA);
		if (u->ep0 == USB_EP0_DATA_OUT && u->ep0_got < CDC_LINE_CODING_SIZE)
			u->ep0_buf[u->ep0_got++] = b;
	}
	int_clear(BL702_USB_INT_EP0_OUT_DONE);
	if (u->ep0 == USB_EP0_DATA_OUT) {
		if (u->ep0_got < CDC_LINE_CODING_SIZE) {
			ep0_arm();
			return;
		}
		for (uint32_t i = 0; i < CDC_LINE_CODING_SIZE; i++)
			u->line_coding[i] = u->ep0_buf[i];
		ep0_send(0, 0);
	}
	u->ep0 = USB_EP0_IDLE;
}

static void handle_ep1_out(struct usb_cdc *u)
{
	uint32_t n = rx_count(BL702_USB_EP1_FIFO_STATUS, BL702_USB_EP1_RX_FIFO_CNT_POS);
	if (ring_free(u->rx_head, u->rx_tail, USB_CDC_RX_RING) < n)
		return;
	for (uint32_t i = 0; i < n; i++) {
		u->rx[u->rx_head] = hal_read32(BL702_USB_EP1_RX_FIFO_RDATA);
		u->rx_head = (u->rx_head + 1) % USB_CDC_RX_RING;
	}
	int_clear(BL702_USB_INT_EP1_DONE);
	epx_arm(BL702_USB_EP1_CONFIG);
}

static void service_tx(struct usb_cdc *u)
{
	if (!epx_free(BL702_USB_EP2_CONFIG))
		return;
	uint32_t avail = ring_used(u->tx_head, u->tx_tail, USB_CDC_TX_RING);
	if (avail == 0) {
		if (u->zlp_due) {
			u->zlp_due = false;
			epx_arm(BL702_USB_EP2_CONFIG);
		}
		return;
	}
	uint32_t n = avail < USB_FS_MAX_PACKET ? avail : USB_FS_MAX_PACKET;
	for (uint32_t i = 0; i < n; i++) {
		hal_write32(BL702_USB_EP2_TX_FIFO_WDATA, u->tx[u->tx_tail]);
		u->tx_tail = (u->tx_tail + 1) % USB_CDC_TX_RING;
	}
	u->zlp_due = n == USB_FS_MAX_PACKET;
	epx_arm(BL702_USB_EP2_CONFIG);
}

void usb_cdc_service(struct usb_cdc *u)
{
	if (int_pending(BL702_USB_INT_RESET)) {
		u->bus_reset = true;
		int_clear(BL702_USB_INT_RESET);
	}
	if (int_pending(BL702_USB_INT_EP0_SETUP_DONE))
		handle_setup(u);
	if (int_pending(BL702_USB_INT_EP0_OUT_DONE))
		handle_ep0_out(u);
	if (int_pending(BL702_USB_INT_EP0_IN_CMD))
		int_clear(BL702_USB_INT_EP0_IN_CMD);
	if (int_pending(BL702_USB_INT_REND))
		int_clear(BL702_USB_INT_REND);
	if (int_pending(BL702_USB_INT_EP1_DONE))
		handle_ep1_out(u);
	if (int_pending(BL702_USB_INT_EP2_CMD))
		int_clear(BL702_USB_INT_EP2_CMD);
	if (int_pending(BL702_USB_INT_EP3_CMD)) {
		epx_arm(BL702_USB_EP3_CONFIG);
		int_clear(BL702_USB_INT_EP3_CMD);
	}
	service_tx(u);
}

uint32_t usb_cdc_read(struct usb_cdc *u, uint8_t *data, uint32_t cap)
{
	uint32_t n = 0;
	while (n < cap && u->rx_tail != u->rx_head) {
		data[n++] = u->rx[u->rx_tail];
		u->rx_tail = (u->rx_tail + 1) % USB_CDC_RX_RING;
	}
	return n;
}

void usb_cdc_write(struct usb_cdc *u, const uint8_t *data, uint32_t len)
{
	for (uint32_t i = 0; i < len; ) {
		if (ring_free(u->tx_head, u->tx_tail, USB_CDC_TX_RING) == 0) {
			usb_cdc_service(u);
			continue;
		}
		u->tx[u->tx_head] = data[i++];
		u->tx_head = (u->tx_head + 1) % USB_CDC_TX_RING;
	}
}
