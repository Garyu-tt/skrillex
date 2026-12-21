# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit microbenchmark, deliberately excluded from timing-sensitive CI gates.
$(BUILD_DIR)/x64-rep-benchmark: tests/x64_rep_benchmark.c tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_stack_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-stos-page: tests/x64_stos_page_regression.c tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_LINUX_DIRECT_PROGRESS $(filter-out tests/x64_system_stack_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-stos-page: tests/x64_stos_page_regression.c tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_LINUX_DIRECT_PROGRESS -static $(filter-out tests/x64_system_stack_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

HOST_TESTS += x64-stos-page
AARCH64_TESTS += x64-stos-page
check: $(BUILD_DIR)/x64-stos-page
check-aarch64: $(BUILD_DIR)/aarch64/x64-stos-page

$(BUILD_DIR)/x64-movs-page: tests/x64_movs_page_regression.c tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_LINUX_DIRECT_PROGRESS $(filter-out tests/x64_system_stack_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-movs-page: tests/x64_movs_page_regression.c tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_LINUX_DIRECT_PROGRESS -static $(filter-out tests/x64_system_stack_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

HOST_TESTS += x64-movs-page
AARCH64_TESTS += x64-movs-page
check: $(BUILD_DIR)/x64-movs-page
check-aarch64: $(BUILD_DIR)/aarch64/x64-movs-page
