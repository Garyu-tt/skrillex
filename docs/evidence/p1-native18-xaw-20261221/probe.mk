# SPDX-License-Identifier: GPL-3.0-or-later
include Makefile
reproduce: reproduce.c $(X64_TEST) $(HEADERS)
	$(CC) $(CPPFLAGS) -Itests -O1 $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter %.c,$^) $(LDFLAGS) -o "$@"
