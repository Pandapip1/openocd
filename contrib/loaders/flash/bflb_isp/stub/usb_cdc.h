/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_USB_CDC_H
#define BFLB_ISP_USB_CDC_H

#include <stdbool.h>
#include <stdint.h>

#include "../bflb_isp_proto.h"

#define BL702_USB_BASE			0x4000d800u
#define BL702_USB_CONFIG		(BL702_USB_BASE + 0x000)
#define BL702_USB_INT_STS		(BL702_USB_BASE + 0x024)
#define BL702_USB_INT_CLEAR		(BL702_USB_BASE + 0x02c)
#define BL702_USB_EP1_CONFIG		(BL702_USB_BASE + 0x040)
#define BL702_USB_EP2_CONFIG		(BL702_USB_BASE + 0x044)
#define BL702_USB_EP3_CONFIG		(BL702_USB_BASE + 0x048)
#define BL702_USB_EP0_FIFO_STATUS	(BL702_USB_BASE + 0x104)
#define BL702_USB_EP0_TX_FIFO_WDATA	(BL702_USB_BASE + 0x108)
#define BL702_USB_EP0_RX_FIFO_RDATA	(BL702_USB_BASE + 0x10c)
#define BL702_USB_EP1_FIFO_STATUS	(BL702_USB_BASE + 0x114)
#define BL702_USB_EP1_RX_FIFO_RDATA	(BL702_USB_BASE + 0x11c)
#define BL702_USB_EP2_TX_FIFO_WDATA	(BL702_USB_BASE + 0x128)

#define BL702_USB_INT_RESET		1
#define BL702_USB_INT_EP0_SETUP_DONE	5
#define BL702_USB_INT_EP0_IN_CMD	6
#define BL702_USB_INT_EP0_OUT_DONE	9
#define BL702_USB_INT_EP1_DONE		11
#define BL702_USB_INT_EP2_CMD		12
#define BL702_USB_INT_EP3_CMD		14
#define BL702_USB_INT_REND		27

#define BL702_USB_CR_EP0_SW_SIZE_POS	16
#define BL702_USB_CR_EP0_SW_SIZE_MASK	0xffu
#define BL702_USB_CR_EP0_SW_STALL_POS	24
#define BL702_USB_CR_EP0_SW_NACK_IN_POS	25
#define BL702_USB_CR_EP0_SW_NACK_OUT_POS	26
#define BL702_USB_CR_EP0_SW_RDY_POS	27
#define BL702_USB_STS_EP0_SW_RDY_POS	28
#define BL702_USB_CR_EPX_STALL_POS	16
#define BL702_USB_CR_EPX_NACK_POS	17
#define BL702_USB_CR_EPX_RDY_POS	18
#define BL702_USB_STS_EPX_RDY_POS	19

#define BL702_USB_EP0_RX_FIFO_CNT_POS	16
#define BL702_USB_EP1_RX_FIFO_CNT_POS	16
#define BL702_USB_RX_FIFO_CNT_MASK	0x7fu

#define USB_FS_MAX_PACKET		64
#define USB_SETUP_SIZE			8
#define USB_SETUP_BM_REQUEST_TYPE	0
#define USB_SETUP_B_REQUEST		1
#define USB_SETUP_W_LENGTH		6
#define CDC_LINE_CODING_SIZE		7
#define CDC_LINE_CODING_DATA_BITS_POS	6
#define CDC_DEFAULT_DATA_BITS		8

#define USB_REQ_TYPE_CLASS_OUT_IFACE	0x21
#define USB_REQ_TYPE_CLASS_IN_IFACE	0xa1
#define CDC_REQ_SET_LINE_CODING		0x20
#define CDC_REQ_GET_LINE_CODING		0x21
#define CDC_REQ_SET_CONTROL_LINE_STATE	0x22
#define CDC_REQ_SEND_BREAK		0x23

#define USB_CDC_RX_RING			1024
#define USB_CDC_TX_RING			2048

enum usb_ep0_stage {
	USB_EP0_IDLE,
	USB_EP0_DATA_OUT,
	USB_EP0_STATUS_OUT,
};

struct usb_cdc {
	enum usb_ep0_stage ep0;
	uint8_t ep0_buf[CDC_LINE_CODING_SIZE];
	uint32_t ep0_got;
	uint8_t line_coding[CDC_LINE_CODING_SIZE];
	uint8_t rx[USB_CDC_RX_RING];
	uint32_t rx_head;
	uint32_t rx_tail;
	uint8_t tx[USB_CDC_TX_RING];
	uint32_t tx_head;
	uint32_t tx_tail;
	bool zlp_due;
	bool bus_reset;
};

void usb_cdc_init(struct usb_cdc *u);
void usb_cdc_service(struct usb_cdc *u);
uint32_t usb_cdc_read(struct usb_cdc *u, uint8_t *data, uint32_t cap);
void usb_cdc_write(struct usb_cdc *u, const uint8_t *data, uint32_t len);

#endif
