/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef BFLB_ISP_STUB_RUNTIME_H
#define BFLB_ISP_STUB_RUNTIME_H

#include "platform_bl702.h"
#include "stub.h"
#include "usb_cdc.h"

struct stub_runtime {
	struct usb_cdc usb;
	struct stub stub;
	struct bl702_platform platform;
	struct stub_platform stub_platform;
};

void stub_runtime_init(struct stub_runtime *rt);
void stub_runtime_step(struct stub_runtime *rt);

#endif
