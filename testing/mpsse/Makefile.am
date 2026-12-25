# SPDX-License-Identifier: GPL-2.0-or-later

if FTDI
check_PROGRAMS = test-mpsse
TESTS = test-mpsse

test_mpsse_SOURCES = \
	test-mpsse.c \
	$(top_srcdir)/src/helper/binarybuffer.c \
	$(top_srcdir)/src/helper/time_support_common.c

test_mpsse_CPPFLAGS = \
	$(AM_CPPFLAGS) \
	-I$(top_srcdir)/src \
	-I$(top_srcdir)/src/jtag/drivers \
	$(LIBUSB1_CFLAGS)

test_mpsse_LDADD = $(LIBUSB1_LIBS)
endif
