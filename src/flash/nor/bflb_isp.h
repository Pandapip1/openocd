/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef OPENOCD_FLASH_NOR_BFLB_ISP_H
#define OPENOCD_FLASH_NOR_BFLB_ISP_H

#include <stdint.h>

const uint8_t *bflb_isp_stub(uint32_t *len);
void bflb_isp_sim_register(void);

#endif
