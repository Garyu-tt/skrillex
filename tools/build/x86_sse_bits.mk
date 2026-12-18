# SPDX-License-Identifier: GPL-3.0-or-later
HOST_TESTS += x64-sse-bits x64-sse-bits-default
AARCH64_TESTS += x64-sse-bits x64-sse-bits-default
SSE_BITS_SOURCES = tests/x64_sse_bits_regression.c $(X64_TEST)
SSE_BITS_DEPS = tests/x64_sse_integer_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(HEADERS)
# This file is included after the main check target's prerequisites expand.
check: $(BUILD_DIR)/x64-sse-bits $(BUILD_DIR)/x64-sse-bits-default
check-aarch64: $(BUILD_DIR)/aarch64/x64-sse-bits $(BUILD_DIR)/aarch64/x64-sse-bits-default
$(BUILD_DIR)/x64-sse-bits: $(SSE_BITS_SOURCES) $(SSE_BITS_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(SSE_BITS_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/x64-sse-bits-default: $(SSE_BITS_SOURCES) $(SSE_BITS_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_BITS_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-bits: $(SSE_BITS_SOURCES) $(SSE_BITS_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(SSE_BITS_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-bits-default: $(SSE_BITS_SOURCES) $(SSE_BITS_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(SSE_BITS_SOURCES) $(LDFLAGS) -o "$@"
