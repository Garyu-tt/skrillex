# SPDX-License-Identifier: GPL-3.0-or-later
PF_CONTINUATION_TEST = tests/x64_page_fault_continuation_regression.c $(X64_TEST)

$(BUILD_DIR)/x64-pf-continuation: $(PF_CONTINUATION_TEST) tests/x64_system_fault_regression.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(PF_CONTINUATION_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-pf-continuation: $(PF_CONTINUATION_TEST) tests/x64_system_fault_regression.c $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(PF_CONTINUATION_TEST) $(LDFLAGS) -o "$@"
