# Legacy bit movement is independent of the optional floating arithmetic backend.
HOST_TESTS += x64-sse-scalar-moves x64-sse-scalar-moves-default
AARCH64_TESTS += x64-sse-scalar-moves x64-sse-scalar-moves-default
SSE_MOVE_SOURCES = tests/x64_sse_scalar_move_regression.c $(X64_TEST)
SSE_MOVE_DEPS = tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(HEADERS)
$(BUILD_DIR)/x64-sse-scalar-moves: $(SSE_MOVE_SOURCES) $(SSE_MOVE_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(SSE_MOVE_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/x64-sse-scalar-moves-default: $(SSE_MOVE_SOURCES) $(SSE_MOVE_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_MOVE_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-scalar-moves: $(SSE_MOVE_SOURCES) $(SSE_MOVE_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(SSE_MOVE_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-scalar-moves-default: $(SSE_MOVE_SOURCES) $(SSE_MOVE_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(SSE_MOVE_SOURCES) $(LDFLAGS) -o "$@"

# These includes follow the main check target; attach prerequisites explicitly.
check: $(BUILD_DIR)/x64-sse-scalar-moves $(BUILD_DIR)/x64-sse-scalar-moves-default
check-aarch64: $(BUILD_DIR)/aarch64/x64-sse-scalar-moves $(BUILD_DIR)/aarch64/x64-sse-scalar-moves-default
