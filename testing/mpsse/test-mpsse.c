// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Tests of the MPSSE queue and flush against a simulated FTDI device.
 *
 * mpsse.c is included to reach struct mpsse_ctx. The libusb functions that
 * move data are provided here, so the tests need neither hardware nor a
 * running libusb context.
 */

#include "mpsse.c"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>

int debug_level = LOG_LVL_INFO;

/*
 * Time is virtual: it advances only when the simulated device is polled, by
 * SIM_STEP_MS each time, so the tests do not depend on the speed of the host.
 */
#define SIM_STEP_MS		1
#define FTDI_STATUS_BYTES	2
#define FTDI_STATUS_0		0x01
#define FTDI_STATUS_1		0x60
#define SIM_MAX_POLLS		100000

static int64_t sim_now_ms;

int64_t timeval_ms(void)
{
	return sim_now_ms;
}

void log_printf_lf(enum log_levels level, const char *file, unsigned int line,
		const char *function, const char *format, ...)
{
	if (level > LOG_LVL_ERROR)
		return;
	va_list args;
	va_start(args, format);
	fputs("log: ", stderr);
	vfprintf(stderr, format, args);
	fputc('\n', stderr);
	va_end(args);
}

void keep_alive(void)
{
}

bool jtag_libusb_match_ids(struct libusb_device_descriptor *dev_desc,
		const uint16_t vids[], const uint16_t pids[])
{
	return false;
}

enum sim_event {
	SIM_NONE,
	SIM_EVENT_ERROR,
};

static struct {
	struct libusb_transfer *write_transfer;
	struct libusb_transfer *read_transfer;
	bool cancelled_write;
	bool cancelled_read;
	bool gone;
	enum sim_event event;
	unsigned int polls;
	int64_t read_submitted_ms;
	bool status_only;
} sim;

static void sim_reset(enum sim_event event)
{
	memset(&sim, 0, sizeof(sim));
	sim_now_ms = 0;
	sim.event = event;
}

int libusb_control_transfer(libusb_device_handle *dev_handle, uint8_t request_type,
		uint8_t request, uint16_t value, uint16_t index, unsigned char *data,
		uint16_t length, unsigned int timeout)
{
	return 0;
}

int libusb_submit_transfer(struct libusb_transfer *transfer)
{
	if (sim.gone)
		return LIBUSB_ERROR_NO_DEVICE;

	if (transfer->endpoint & LIBUSB_ENDPOINT_IN) {
		sim.read_transfer = transfer;
		sim.read_submitted_ms = sim_now_ms;
	} else {
		sim.write_transfer = transfer;
	}
	return LIBUSB_SUCCESS;
}

int libusb_cancel_transfer(struct libusb_transfer *transfer)
{
	if (transfer == sim.write_transfer)
		sim.cancelled_write = true;
	if (transfer == sim.read_transfer)
		sim.cancelled_read = true;
	return LIBUSB_SUCCESS;
}

/*
 * The device accepts every write at once and never answers a read, which
 * times out after the timeout of its transfer. In status-only mode it answers
 * every read at once with the two status bytes of an FTDI packet and no data.
 * Time passes in steps of SIM_STEP_MS. A transfer that was cancelled is
 * reported as cancelled. After an event error the device is gone and takes no
 * more transfers.
 */
int libusb_handle_events_timeout_completed(libusb_context *ctx, struct timeval *tv, int *completed)
{
	if (sim.event == SIM_EVENT_ERROR) {
		sim.event = SIM_NONE;
		sim.gone = true;
		return LIBUSB_ERROR_IO;
	}

	sim_now_ms += SIM_STEP_MS;

	if (++sim.polls > SIM_MAX_POLLS) {
		fprintf(stderr, "FAIL: the flush did not end after %u polls\n", SIM_MAX_POLLS);
		exit(EXIT_FAILURE);
	}

	struct libusb_transfer *t = sim.write_transfer;
	if (t) {
		sim.write_transfer = NULL;
		if (sim.cancelled_write) {
			t->status = LIBUSB_TRANSFER_CANCELLED;
			t->actual_length = 0;
		} else {
			t->status = LIBUSB_TRANSFER_COMPLETED;
			t->actual_length = t->length;
		}
		t->callback(t);
	}

	t = sim.read_transfer;
	if (t && sim.cancelled_read) {
		sim.read_transfer = NULL;
		t->status = LIBUSB_TRANSFER_CANCELLED;
		t->actual_length = 0;
		t->callback(t);
	} else if (t && sim.status_only) {
		sim.read_transfer = NULL;
		t->buffer[0] = FTDI_STATUS_0;
		t->buffer[1] = FTDI_STATUS_1;
		t->status = LIBUSB_TRANSFER_COMPLETED;
		t->actual_length = FTDI_STATUS_BYTES;
		t->callback(t);
	} else if (t && sim_now_ms - sim.read_submitted_ms >= t->timeout) {
		sim.read_transfer = NULL;
		t->status = LIBUSB_TRANSFER_TIMED_OUT;
		t->actual_length = 0;
		t->callback(t);
	}

	return LIBUSB_SUCCESS;
}

#define READ_TIMEOUT_MS		100

#define IN_ENDPOINT		(LIBUSB_ENDPOINT_IN | 1)
#define OUT_ENDPOINT		(LIBUSB_ENDPOINT_OUT | 2)

/* Maximum packet size of a high-speed bulk endpoint. */
#define PACKET_SIZE		512

/* The read chunk is one packet. */
#define READ_CHUNK_SIZE		PACKET_SIZE

/* A buffer that cannot hold the command used to fail a flush in the middle. */
#define SMALL_BUFFER_SIZE	64
#define FAILING_COMMAND_BYTES	(4 * SMALL_BUFFER_SIZE)

/* A buffer that holds the stalled command and its read. */
#define LARGE_BUFFER_SIZE	(2 * PACKET_SIZE)

static struct mpsse_ctx *ctx_new(unsigned int buffer_size, unsigned int read_timeout_ms)
{
	struct mpsse_ctx *ctx = calloc(1, sizeof(*ctx));
	if (!ctx)
		abort();
	bit_copy_queue_init(&ctx->read_queue);
	ctx->type = TYPE_FT2232H;
	ctx->in_ep = IN_ENDPOINT;
	ctx->out_ep = OUT_ENDPOINT;
	ctx->max_packet_size = PACKET_SIZE;
	ctx->read_chunk_size = READ_CHUNK_SIZE;
	ctx->read_size = buffer_size;
	ctx->write_size = buffer_size;
	ctx->read_chunk = calloc(1, ctx->read_chunk_size);
	ctx->read_buffer = calloc(1, ctx->read_size);
	ctx->write_buffer = calloc(1, ctx->write_size);
	if (!ctx->read_chunk || !ctx->read_buffer || !ctx->write_buffer)
		abort();
	ctx->usb_read_timeout = read_timeout_ms;
	ctx->usb_write_timeout = read_timeout_ms;
	return ctx;
}

static void ctx_free(struct mpsse_ctx *ctx)
{
	bit_copy_discard(&ctx->read_queue);
	free(ctx->read_chunk);
	free(ctx->read_buffer);
	free(ctx->write_buffer);
	free(ctx);
}

static int failures;

#define CHECK(cond, ...) \
	do { \
		if (!(cond)) { \
			fprintf(stderr, "FAIL %s:%d: ", __func__, __LINE__); \
			fprintf(stderr, __VA_ARGS__); \
			fputc('\n', stderr); \
			failures++; \
		} \
	} while (0)

static void test_flush_failure_inside_a_command(void)
{
	/* The buffer holds less than the command, so queueing it flushes. */
	struct mpsse_ctx *ctx = ctx_new(SMALL_BUFFER_SIZE, READ_TIMEOUT_MS);
	uint8_t out[FAILING_COMMAND_BYTES] = { 0 };

	sim_reset(SIM_EVENT_ERROR);
	mpsse_clock_data_out(ctx, out, 0, sizeof(out) * CHAR_BIT, 0);

	CHECK(ctx->retval != ERROR_OK, "the failed flush was not stored");
	CHECK(ctx->write_count < ctx->write_size, "write_count %u beyond the buffer", ctx->write_count);

	/* The stored error is reported, and the buffers are consistent. */
	int retval = mpsse_flush(ctx);
	CHECK(retval != ERROR_OK, "the stored error was not reported");
	CHECK(ctx->write_count == 0 && ctx->read_count == 0, "buffers not purged after the report");

	ctx_free(ctx);
}

#define STALL_CLOCKS		2000
#define STALL_BYTES		(STALL_CLOCKS / CHAR_BIT)

/* A read that never completes fails the flush when its transfer times out. */
static void test_stalled_read_times_out(void)
{
	struct mpsse_ctx *ctx = ctx_new(LARGE_BUFFER_SIZE, READ_TIMEOUT_MS);
	uint8_t out[STALL_BYTES] = { 0 };
	uint8_t in[STALL_BYTES];

	sim_reset(SIM_NONE);
	mpsse_clock_data(ctx, out, 0, in, 0, STALL_CLOCKS, 0);
	CHECK(ctx->retval == ERROR_OK, "queueing failed");

	int64_t start = timeval_ms();
	int retval = mpsse_flush(ctx);
	int64_t elapsed = timeval_ms() - start;

	CHECK(retval == ERROR_FAIL, "flush returned %d", retval);
	CHECK(elapsed == READ_TIMEOUT_MS, "failed after %" PRId64 " ms, expected %d ms",
		elapsed, READ_TIMEOUT_MS);
	CHECK(ctx->write_count == 0 && ctx->read_count == 0, "buffers not purged");

	ctx_free(ctx);
}

#define STALL_FREQUENCY_HZ	10000
#define MS_PER_S		1000

/*
 * Polls from the start of the flush to its end, besides the time allowed:
 * the first poll completes the write, which counts as progress, the watchdog
 * fires at the first poll after more than the allowed time, and the next poll
 * reports the cancelled transfers.
 */
#define WATCHDOG_POLLS		3

static void status_only_flush(int frequency, int64_t expected_ms)
{
	struct mpsse_ctx *ctx = ctx_new(LARGE_BUFFER_SIZE, READ_TIMEOUT_MS);
	uint8_t out[STALL_BYTES] = { 0 };
	uint8_t in[STALL_BYTES];

	sim_reset(SIM_NONE);
	sim.status_only = true;
	int actual = mpsse_set_frequency(ctx, frequency);
	CHECK(actual >= 0, "frequency %d not accepted", frequency);
	mpsse_clock_data(ctx, out, 0, in, 0, STALL_CLOCKS, 0);
	CHECK(ctx->retval == ERROR_OK, "queueing failed");

	if (frequency)
		expected_ms += STALL_CLOCKS * MS_PER_S / actual;
	expected_ms += WATCHDOG_POLLS * SIM_STEP_MS;

	int64_t start = timeval_ms();
	int retval = mpsse_flush(ctx);
	int64_t elapsed = timeval_ms() - start;

	CHECK(retval == ERROR_TIMEOUT_REACHED, "flush returned %d", retval);
	CHECK(elapsed == expected_ms,
		"gave up after %" PRId64 " ms at %d Hz, expected %" PRId64 " ms",
		elapsed, frequency, expected_ms);
	CHECK(ctx->write_count == 0 && ctx->read_count == 0, "buffers not purged");

	ctx_free(ctx);
}

static void test_status_only_flush_at_fixed_frequency(void)
{
	status_only_flush(STALL_FREQUENCY_HZ, READ_TIMEOUT_MS);
}

static void test_status_only_flush_with_adaptive_clocking(void)
{
	status_only_flush(0, READ_TIMEOUT_MS);
}

int main(void)
{
	test_flush_failure_inside_a_command();
	test_stalled_read_times_out();
	test_status_only_flush_at_fixed_frequency();
	test_status_only_flush_with_adaptive_clocking();

	if (failures)
		return EXIT_FAILURE;
	printf("PASS\n");
	return EXIT_SUCCESS;
}
