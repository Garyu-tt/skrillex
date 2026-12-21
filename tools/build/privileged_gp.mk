# SPDX-License-Identifier: GPL-3.0-or-later
PRIVILEGED_GP_SOURCES = tests/x64_privileged_gp_regression.c tests/x64_system_privilege_regression.c $(X64_TEST) $(HEADERS)
PRIVILEGED_GP_C = $(filter-out tests/x64_system_privilege_regression.c,$(filter %.c,$(PRIVILEGED_GP_SOURCES)))

$(BUILD_DIR)/x64-privileged-gp: $(PRIVILEGED_GP_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(PRIVILEGED_GP_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-privileged-gp-default: $(PRIVILEGED_GP_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(PRIVILEGED_GP_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-privileged-gp: $(PRIVILEGED_GP_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(PRIVILEGED_GP_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-privileged-gp-default: $(PRIVILEGED_GP_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(PRIVILEGED_GP_C) $(LDFLAGS) -o "$@"

.PHONY: check-x64-privileged-gp
check-x64-privileged-gp: $(BUILD_DIR)/x64-privileged-gp $(BUILD_DIR)/x64-privileged-gp-default
	$(BUILD_DIR)/x64-privileged-gp
	$(BUILD_DIR)/x64-privileged-gp-default
