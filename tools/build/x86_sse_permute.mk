HOST_TESTS += x64-sse-permute x64-sse-permute-default
AARCH64_TESTS += x64-sse-permute x64-sse-permute-default
SSE_PERMUTE_SOURCES = tests/x64_sse_permute_regression.c $(X64_TEST)
SSE_PERMUTE_DEPS = tests/x64_sse_integer_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(HEADERS)
$(BUILD_DIR)/x64-sse-permute: $(SSE_PERMUTE_SOURCES) $(SSE_PERMUTE_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(SSE_PERMUTE_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/x64-sse-permute-default: $(SSE_PERMUTE_SOURCES) $(SSE_PERMUTE_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_PERMUTE_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-permute: $(SSE_PERMUTE_SOURCES) $(SSE_PERMUTE_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(SSE_PERMUTE_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-permute-default: $(SSE_PERMUTE_SOURCES) $(SSE_PERMUTE_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(SSE_PERMUTE_SOURCES) $(LDFLAGS) -o "$@"

check: $(BUILD_DIR)/x64-sse-permute $(BUILD_DIR)/x64-sse-permute-default
check-aarch64: $(BUILD_DIR)/aarch64/x64-sse-permute $(BUILD_DIR)/aarch64/x64-sse-permute-default
