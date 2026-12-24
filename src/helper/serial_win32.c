// SPDX-License-Identifier: GPL-2.0-or-later

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef _WIN32

#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

#include "log.h"
#include "serial.h"

#define SERIAL_WIN32_BAUD	CBR_115200
#define SERIAL_WIN32_PATH_MAX	64

struct serial_win32_port {
	struct serial_port port;
	HANDLE handle;
};

static int win32_write(struct serial_port *port, const uint8_t *data, size_t len)
{
	struct serial_win32_port *p = (struct serial_win32_port *)port;
	while (len) {
		DWORD n = 0;
		if (!WriteFile(p->handle, data, (DWORD)len, &n, NULL)) {
			LOG_ERROR("serial write failed: error %lu", GetLastError());
			return ERROR_FAIL;
		}
		data += n;
		len -= n;
	}
	return ERROR_OK;
}

static int win32_read(struct serial_port *port, uint8_t *data, size_t cap, unsigned int timeout_ms, size_t *got)
{
	struct serial_win32_port *p = (struct serial_win32_port *)port;
	COMMTIMEOUTS t = {
		.ReadIntervalTimeout = MAXDWORD,
		.ReadTotalTimeoutMultiplier = MAXDWORD,
		.ReadTotalTimeoutConstant = timeout_ms,
	};
	*got = 0;
	if (!SetCommTimeouts(p->handle, &t)) {
		LOG_ERROR("serial timeout setup failed: error %lu", GetLastError());
		return ERROR_FAIL;
	}
	DWORD n = 0;
	if (!ReadFile(p->handle, data, (DWORD)cap, &n, NULL)) {
		LOG_ERROR("serial read failed: error %lu", GetLastError());
		return ERROR_FAIL;
	}
	*got = n;
	return ERROR_OK;
}

static int win32_drain(struct serial_port *port)
{
	struct serial_win32_port *p = (struct serial_win32_port *)port;
	if (!FlushFileBuffers(p->handle)) {
		LOG_ERROR("serial drain failed: error %lu", GetLastError());
		return ERROR_FAIL;
	}
	return ERROR_OK;
}

static void win32_close(struct serial_port *port)
{
	struct serial_win32_port *p = (struct serial_win32_port *)port;
	CloseHandle(p->handle);
	free(p);
}

static const struct serial_ops win32_ops = {
	.write = win32_write,
	.read = win32_read,
	.drain = win32_drain,
	.close = win32_close,
};

int serial_os_open(const char *name, struct serial_port **port)
{
	char path[SERIAL_WIN32_PATH_MAX];
	snprintf(path, sizeof(path), "\\\\.\\%s", name);
	HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (h == INVALID_HANDLE_VALUE) {
		LOG_ERROR("cannot open serial port '%s': error %lu", name, GetLastError());
		return ERROR_FAIL;
	}
	DCB dcb = { .DCBlength = sizeof(dcb) };
	if (!GetCommState(h, &dcb)) {
		LOG_ERROR("cannot read the settings of '%s': error %lu", name, GetLastError());
		CloseHandle(h);
		return ERROR_FAIL;
	}
	dcb.BaudRate = SERIAL_WIN32_BAUD;
	dcb.ByteSize = 8;
	dcb.Parity = NOPARITY;
	dcb.StopBits = ONESTOPBIT;
	dcb.fBinary = TRUE;
	dcb.fParity = FALSE;
	dcb.fOutxCtsFlow = FALSE;
	dcb.fOutxDsrFlow = FALSE;
	dcb.fDtrControl = DTR_CONTROL_ENABLE;
	dcb.fRtsControl = RTS_CONTROL_ENABLE;
	dcb.fOutX = FALSE;
	dcb.fInX = FALSE;
	if (!SetCommState(h, &dcb)) {
		LOG_ERROR("cannot configure '%s': error %lu", name, GetLastError());
		CloseHandle(h);
		return ERROR_FAIL;
	}
	struct serial_win32_port *p = calloc(1, sizeof(*p));
	if (!p) {
		CloseHandle(h);
		return ERROR_FAIL;
	}
	p->port.ops = &win32_ops;
	p->handle = h;
	*port = &p->port;
	return ERROR_OK;
}

#endif
