# Explicit environment/state integration, without CPUID feature promotion.
HOST_TESTS += x64-x87-environment x64-x87-environment-default
AARCH64_TESTS += x64-x87-environment x64-x87-environment-default
X87_ENV_SOURCES = tests/x64_x87_environment_regression.c $(X64_TEST)
X87_ENV_DEPS = tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(HEADERS)
$(BUILD_DIR)/x64-x87-environment: $(X87_ENV_SOURCES) $(X87_ENV_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(X87_ENV_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/x64-x87-environment-default: $(X87_ENV_SOURCES) $(X87_ENV_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(X87_ENV_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-x87-environment: $(X87_ENV_SOURCES) $(X87_ENV_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(X87_ENV_SOURCES) $(LDFLAGS) -o "$@"
$(BUILD_DIR)/aarch64/x64-x87-environment-default: $(X87_ENV_SOURCES) $(X87_ENV_DEPS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(X87_ENV_SOURCES) $(LDFLAGS) -o "$@"
