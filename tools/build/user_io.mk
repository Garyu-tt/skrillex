# SPDX-License-Identifier: GPL-3.0-or-later
USER_IO_SOURCES = tests/x64_user_io_regression.c tests/x64_system_privilege_regression.c $(X64_TEST) $(HEADERS)
USER_IO_C = $(filter-out tests/x64_system_privilege_regression.c,$(filter %.c,$(USER_IO_SOURCES)))

$(BUILD_DIR)/x64-user-io: $(USER_IO_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(USER_IO_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-user-io-default: $(USER_IO_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(USER_IO_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-user-io-native-oracle: tests/x64_user_io_native_oracle.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-user-io: $(USER_IO_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(USER_IO_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-user-io-default: $(USER_IO_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(USER_IO_C) $(LDFLAGS) -o "$@"

.PHONY: check-x64-user-io
check-x64-user-io: $(BUILD_DIR)/x64-user-io $(BUILD_DIR)/x64-user-io-default
	$(BUILD_DIR)/x64-user-io
	$(BUILD_DIR)/x64-user-io-default
