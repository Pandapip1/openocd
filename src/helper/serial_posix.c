// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifndef _WIN32

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "log.h"
#include "serial.h"

#define SERIAL_POSIX_BAUD	B115200

struct serial_posix_port {
	struct serial_port port;
	int fd;
};

static int posix_write(struct serial_port *port, const uint8_t *data, size_t len)
{
	struct serial_posix_port *p = (struct serial_posix_port *)port;
	while (len) {
		ssize_t n = write(p->fd, data, len);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			LOG_ERROR("serial write failed: %s", strerror(errno));
			return ERROR_FAIL;
		}
		data += n;
		len -= n;
	}
	return ERROR_OK;
}

static int posix_read(struct serial_port *port, uint8_t *data, size_t cap, unsigned int timeout_ms, size_t *got)
{
	struct serial_posix_port *p = (struct serial_posix_port *)port;
	struct pollfd pfd = { .fd = p->fd, .events = POLLIN };
	*got = 0;
	int r = poll(&pfd, 1, timeout_ms);
	if (r < 0) {
		if (errno == EINTR)
			return ERROR_OK;
		LOG_ERROR("serial poll failed: %s", strerror(errno));
		return ERROR_FAIL;
	}
	if (r == 0)
		return ERROR_OK;
	ssize_t n = read(p->fd, data, cap);
	if (n < 0) {
		if (errno == EINTR || errno == EAGAIN)
			return ERROR_OK;
		LOG_ERROR("serial read failed: %s", strerror(errno));
		return ERROR_FAIL;
	}
	*got = n;
	return ERROR_OK;
}

static int posix_drain(struct serial_port *port)
{
	struct serial_posix_port *p = (struct serial_posix_port *)port;
	if (tcdrain(p->fd) != 0) {
		LOG_ERROR("serial drain failed: %s", strerror(errno));
		return ERROR_FAIL;
	}
	return ERROR_OK;
}

static void posix_close(struct serial_port *port)
{
	struct serial_posix_port *p = (struct serial_posix_port *)port;
	close(p->fd);
	free(p);
}

static const struct serial_ops posix_ops = {
	.write = posix_write,
	.read = posix_read,
	.drain = posix_drain,
	.close = posix_close,
};

int serial_os_open(const char *name, struct serial_port **port)
{
	int fd = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (fd < 0) {
		LOG_ERROR("cannot open serial port '%s': %s", name, strerror(errno));
		return ERROR_FAIL;
	}
	struct termios t;
	if (tcgetattr(fd, &t) != 0) {
		LOG_ERROR("cannot read the settings of '%s': %s", name, strerror(errno));
		close(fd);
		return ERROR_FAIL;
	}
	cfmakeraw(&t);
	t.c_cflag |= CLOCAL | CREAD;
	t.c_cc[VMIN] = 0;
	t.c_cc[VTIME] = 0;
	cfsetispeed(&t, SERIAL_POSIX_BAUD);
	cfsetospeed(&t, SERIAL_POSIX_BAUD);
	if (tcsetattr(fd, TCSANOW, &t) != 0) {
		LOG_ERROR("cannot configure '%s': %s", name, strerror(errno));
		close(fd);
		return ERROR_FAIL;
	}
	int flags = fcntl(fd, F_GETFL);
	if (flags < 0 || fcntl(fd, F_SETFL, flags & ~O_NONBLOCK) != 0) {
		LOG_ERROR("cannot make '%s' blocking: %s", name, strerror(errno));
		close(fd);
		return ERROR_FAIL;
	}
	struct serial_posix_port *p = calloc(1, sizeof(*p));
	if (!p) {
		close(fd);
		return ERROR_FAIL;
	}
	p->port.ops = &posix_ops;
	p->fd = fd;
	*port = &p->port;
	return ERROR_OK;
}

#endif
