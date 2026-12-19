# SPDX-License-Identifier: GPL-3.0-or-later
USER_GP_SOURCES = tests/x64_user_gp_regression.c tests/x64_system_privilege_regression.c $(X64_TEST) $(HEADERS)
USER_GP_C = $(filter-out tests/x64_system_privilege_regression.c,$(filter %.c,$(USER_GP_SOURCES)))

$(BUILD_DIR)/x64-user-gp: $(USER_GP_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(USER_GP_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-user-gp-default: $(USER_GP_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(USER_GP_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-user-gp: $(USER_GP_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(USER_GP_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-user-gp-default: $(USER_GP_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(USER_GP_C) $(LDFLAGS) -o "$@"

.PHONY: check-x64-user-gp
check-x64-user-gp: $(BUILD_DIR)/x64-user-gp $(BUILD_DIR)/x64-user-gp-default
	$(BUILD_DIR)/x64-user-gp
	$(BUILD_DIR)/x64-user-gp-default
