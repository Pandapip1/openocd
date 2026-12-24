// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include "serial.h"

int serial_open(const char *name, struct serial_port **port)
{
	size_t prefix = strlen(SERIAL_SIM_PREFIX);
	if (strncmp(name, SERIAL_SIM_PREFIX, prefix) == 0)
		return serial_sim_open(name + prefix, port);
	return serial_os_open(name, port);
}

int serial_write(struct serial_port *port, const uint8_t *data, size_t len)
{
	return port->ops->write(port, data, len);
}

int serial_read(struct serial_port *port, uint8_t *data, size_t cap, unsigned int timeout_ms, size_t *got)
{
	return port->ops->read(port, data, cap, timeout_ms, got);
}

int serial_drain(struct serial_port *port)
{
	return port->ops->drain(port);
}

void serial_close(struct serial_port *port)
{
	if (port)
		port->ops->close(port);
}
