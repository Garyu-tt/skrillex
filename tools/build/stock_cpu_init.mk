# SPDX-License-Identifier: GPL-3.0-or-later
STOCK_CPU_INIT_TEST = tests/x64_stock_cpu_init_regression.c $(X64_TEST)
STOCK_CPU_INIT_FIXTURES = tests/fixtures/p1_ubuntu_cpu_init.h
STOCK_CPU_INIT_PROBE_FLAGS = -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -DSKR_DIAGNOSTIC_PROBE_AMD64_V1

$(BUILD_DIR)/x64-stock-cpu-init: $(STOCK_CPU_INIT_TEST) $(STOCK_CPU_INIT_FIXTURES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(STOCK_CPU_INIT_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-stock-cpu-init-probe: $(STOCK_CPU_INIT_TEST) $(STOCK_CPU_INIT_FIXTURES) $(HEADERS) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(STOCK_CPU_INIT_PROBE_FLAGS) $(STOCK_CPU_INIT_TEST) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-stock-cpu-init: $(STOCK_CPU_INIT_TEST) $(STOCK_CPU_INIT_FIXTURES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(STOCK_CPU_INIT_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-stock-cpu-init-probe: $(STOCK_CPU_INIT_TEST) $(STOCK_CPU_INIT_FIXTURES) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(STOCK_CPU_INIT_PROBE_FLAGS) $(STOCK_CPU_INIT_TEST) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"
