// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "realtime.h"
#include "command.h"
#include "log.h"

#ifdef __APPLE__

#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>

#define NS_PER_US 1000ULL

static uint32_t us_to_mach_time(uint32_t us, const mach_timebase_info_data_t *timebase)
{
	return (uint64_t)us * NS_PER_US * timebase->denom / timebase->numer;
}

/* The constraint is the period: each burst of work has to be done before the next period starts. */
int realtime_thread_enable(uint32_t period_us, uint32_t computation_us)
{
	mach_timebase_info_data_t timebase;
	kern_return_t kr = mach_timebase_info(&timebase);
	if (kr != KERN_SUCCESS) {
		LOG_ERROR("mach_timebase_info failed: %s (%d)", mach_error_string(kr), kr);
		return ERROR_FAIL;
	}

	thread_time_constraint_policy_data_t policy = {
		.period = us_to_mach_time(period_us, &timebase),
		.computation = us_to_mach_time(computation_us, &timebase),
		.constraint = us_to_mach_time(period_us, &timebase),
		.preemptible = 1,
	};

	mach_port_t thread = mach_thread_self();
	kr = thread_policy_set(thread, THREAD_TIME_CONSTRAINT_POLICY,
		(thread_policy_t)&policy, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
	mach_port_deallocate(mach_task_self(), thread);
	if (kr != KERN_SUCCESS) {
		LOG_ERROR("thread_policy_set(THREAD_TIME_CONSTRAINT_POLICY, period %" PRIu32 " us, computation %" PRIu32
			" us) failed: %s (%d)", period_us, computation_us, mach_error_string(kr), kr);
		return ERROR_FAIL;
	}
	return ERROR_OK;
}

#else

int realtime_thread_enable(uint32_t period_us, uint32_t computation_us)
{
	LOG_ERROR("thread_realtime is not implemented on this platform");
	return ERROR_FAIL;
}

#endif

COMMAND_HANDLER(handle_thread_realtime_command)
{
	if (CMD_ARGC != 2)
		return ERROR_COMMAND_SYNTAX_ERROR;

	uint32_t period_us, computation_us;
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[0], period_us);
	COMMAND_PARSE_NUMBER(u32, CMD_ARGV[1], computation_us);
	if (period_us == 0 || computation_us == 0 || computation_us > period_us) {
		command_print(CMD, "need 0 < computation <= period");
		return ERROR_COMMAND_ARGUMENT_INVALID;
	}

	return realtime_thread_enable(period_us, computation_us);
}

static const struct command_registration realtime_command_handlers[] = {
	{
		.name = "thread_realtime",
		.handler = handle_thread_realtime_command,
		.mode = COMMAND_ANY,
		.help = "Put the main thread under realtime scheduling: it gets "
			"computation microseconds of CPU in every period microseconds "
			"and finishes each burst before the period ends. "
			"Fails where the platform has no implementation or refuses.",
		.usage = "period_us computation_us",
	},
	COMMAND_REGISTRATION_DONE
};

int realtime_register_commands(struct command_context *cmd_ctx)
{
	return register_commands(cmd_ctx, NULL, realtime_command_handlers);
}
