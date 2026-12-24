/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef OPENOCD_HELPER_SERIAL_H
#define OPENOCD_HELPER_SERIAL_H

#include <stddef.h>
#include <stdint.h>

#define SERIAL_SIM_PREFIX	"sim:"

struct serial_port;

struct serial_ops {
	int (*write)(struct serial_port *port, const uint8_t *data, size_t len);
	int (*read)(struct serial_port *port, uint8_t *data, size_t cap, unsigned int timeout_ms, size_t *got);
	int (*drain)(struct serial_port *port);
	void (*close)(struct serial_port *port);
};

struct serial_port {
	const struct serial_ops *ops;
};

struct serial_sim_model {
	const char *name;
	void *(*create)(void);
	void (*destroy)(void *dev);
	void (*write)(void *dev, const uint8_t *data, size_t len);
	size_t (*read)(void *dev, uint8_t *data, size_t cap);
	void (*advance_ms)(void *dev, unsigned int ms);
};

int serial_open(const char *name, struct serial_port **port);
int serial_write(struct serial_port *port, const uint8_t *data, size_t len);
int serial_read(struct serial_port *port, uint8_t *data, size_t cap, unsigned int timeout_ms, size_t *got);
int serial_drain(struct serial_port *port);
void serial_close(struct serial_port *port);

int serial_os_open(const char *name, struct serial_port **port);
int serial_sim_open(const char *model, struct serial_port **port);
void serial_sim_register(const struct serial_sim_model *model);

#endif
