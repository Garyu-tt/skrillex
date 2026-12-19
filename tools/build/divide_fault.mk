# SPDX-License-Identifier: GPL-3.0-or-later
DIVIDE_FAULT_SOURCES = tests/x64_divide_fault_regression.c tests/x64_system_privilege_regression.c $(X64_TEST) $(HEADERS)
DIVIDE_FAULT_C = $(filter-out tests/x64_system_privilege_regression.c,$(filter %.c,$(DIVIDE_FAULT_SOURCES)))

$(BUILD_DIR)/x64-divide-fault: $(DIVIDE_FAULT_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(DIVIDE_FAULT_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-divide-fault-default: $(DIVIDE_FAULT_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(DIVIDE_FAULT_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-divide-fault: $(DIVIDE_FAULT_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(DIVIDE_FAULT_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-divide-fault-default: $(DIVIDE_FAULT_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(DIVIDE_FAULT_C) $(LDFLAGS) -o "$@"

.PHONY: check-x64-divide-fault
check-x64-divide-fault: $(BUILD_DIR)/x64-divide-fault $(BUILD_DIR)/x64-divide-fault-default
	$(BUILD_DIR)/x64-divide-fault
	$(BUILD_DIR)/x64-divide-fault-default
