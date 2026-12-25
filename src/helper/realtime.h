/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef OPENOCD_HELPER_REALTIME_H
#define OPENOCD_HELPER_REALTIME_H

#include <stdint.h>

struct command_context;

/**
 * Put the calling thread under time-constraint scheduling: it asks for
 * computation_us of CPU time in every period_us and finishes each burst
 * within the period.
 *
 * @returns ERROR_OK, or ERROR_FAIL when the platform refuses or has no
 * implementation.
 */
int realtime_thread_enable(uint32_t period_us, uint32_t computation_us);

int realtime_register_commands(struct command_context *cmd_ctx);

#endif /* OPENOCD_HELPER_REALTIME_H */
