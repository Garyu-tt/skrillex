HOST_TESTS += x64-sse-integer x64-sse-integer-default
AARCH64_TESTS += x64-sse-integer x64-sse-integer-default
SSE_INTEGER_SOURCES = tests/x64_sse_integer_regression.c $(X64_TEST)
SSE_INTEGER_DEPS = tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(HEADERS)
$(BUILD_DIR)/x64-sse-integer: $(SSE_INTEGER_SOURCES) $(SSE_INTEGER_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(SSE_INTEGER_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/x64-sse-integer-default: $(SSE_INTEGER_SOURCES) $(SSE_INTEGER_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_INTEGER_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-integer: $(SSE_INTEGER_SOURCES) $(SSE_INTEGER_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(SSE_INTEGER_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-integer-default: $(SSE_INTEGER_SOURCES) $(SSE_INTEGER_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(SSE_INTEGER_SOURCES) $(LDFLAGS) -o "$@"

HOST_TESTS += x64-sse-integer-lanes x64-sse-integer-lanes-default
AARCH64_TESTS += x64-sse-integer-lanes x64-sse-integer-lanes-default
SSE_INTEGER_LANES_SOURCES = tests/x64_sse_integer_lane_regression.c $(X64_TEST)
SSE_INTEGER_LANES_DEPS = tests/x64_sse_integer_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(HEADERS)
$(BUILD_DIR)/x64-sse-integer-lanes: $(SSE_INTEGER_LANES_SOURCES) $(SSE_INTEGER_LANES_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(SSE_INTEGER_LANES_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/x64-sse-integer-lanes-default: $(SSE_INTEGER_LANES_SOURCES) $(SSE_INTEGER_LANES_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_INTEGER_LANES_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-integer-lanes: $(SSE_INTEGER_LANES_SOURCES) $(SSE_INTEGER_LANES_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(SSE_INTEGER_LANES_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-sse-integer-lanes-default: $(SSE_INTEGER_LANES_SOURCES) $(SSE_INTEGER_LANES_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(SSE_INTEGER_LANES_SOURCES) $(LDFLAGS) -o "$@"

# HOST_TESTS/AARCH64_TESTS were expanded before this late include.
check: $(addprefix $(BUILD_DIR)/,x64-sse-integer x64-sse-integer-default x64-sse-integer-lanes x64-sse-integer-lanes-default)
check-aarch64: $(addprefix $(BUILD_DIR)/aarch64/,x64-sse-integer x64-sse-integer-default x64-sse-integer-lanes x64-sse-integer-lanes-default)
