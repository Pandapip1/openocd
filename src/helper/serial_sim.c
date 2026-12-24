// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "serial.h"

#define SERIAL_SIM_MAX_MODELS	8

struct serial_sim_port {
	struct serial_port port;
	const struct serial_sim_model *model;
	void *dev;
};

static const struct serial_sim_model *models[SERIAL_SIM_MAX_MODELS];

void serial_sim_register(const struct serial_sim_model *model)
{
	for (unsigned int i = 0; i < SERIAL_SIM_MAX_MODELS; i++) {
		if (models[i] == model)
			return;
		if (!models[i]) {
			models[i] = model;
			return;
		}
	}
	LOG_ERROR("serial sim: no room to register model '%s'", model->name);
}

static int sim_write(struct serial_port *port, const uint8_t *data, size_t len)
{
	struct serial_sim_port *p = (struct serial_sim_port *)port;
	p->model->write(p->dev, data, len);
	return ERROR_OK;
}

static int sim_read(struct serial_port *port, uint8_t *data, size_t cap, unsigned int timeout_ms, size_t *got)
{
	struct serial_sim_port *p = (struct serial_sim_port *)port;
	*got = p->model->read(p->dev, data, cap);
	if (*got == 0) {
		p->model->advance_ms(p->dev, timeout_ms);
		*got = p->model->read(p->dev, data, cap);
	}
	return ERROR_OK;
}

static int sim_drain(struct serial_port *port)
{
	return ERROR_OK;
}

static void sim_close(struct serial_port *port)
{
	struct serial_sim_port *p = (struct serial_sim_port *)port;
	p->model->destroy(p->dev);
	free(p);
}

static const struct serial_ops sim_ops = {
	.write = sim_write,
	.read = sim_read,
	.drain = sim_drain,
	.close = sim_close,
};

int serial_sim_open(const char *model, struct serial_port **port)
{
	for (unsigned int i = 0; i < SERIAL_SIM_MAX_MODELS && models[i]; i++) {
		if (strcmp(models[i]->name, model) != 0)
			continue;
		struct serial_sim_port *p = calloc(1, sizeof(*p));
		if (!p)
			return ERROR_FAIL;
		p->port.ops = &sim_ops;
		p->model = models[i];
		p->dev = p->model->create();
		*port = &p->port;
		return ERROR_OK;
	}
	LOG_ERROR("serial sim: no model named '%s'", model);
	return ERROR_FAIL;
}
