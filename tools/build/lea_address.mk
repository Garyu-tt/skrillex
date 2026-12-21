# SPDX-License-Identifier: GPL-3.0-or-later
LEA_ADDRESS_SOURCES = tests/x64_lea_address_regression.c tests/x64_paged_regression.c $(X64_TEST) $(HEADERS)
LEA_ADDRESS_C = $(filter-out tests/x64_paged_regression.c,$(filter %.c,$(LEA_ADDRESS_SOURCES)))
LEA_ADDRESS_FULL = -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT \
    -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -DSKR_DIAGNOSTIC_PROBE_AMD64_V1

$(BUILD_DIR)/x64-lea-address: $(LEA_ADDRESS_SOURCES) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(LEA_ADDRESS_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-lea-address-full: $(LEA_ADDRESS_SOURCES) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(LEA_ADDRESS_FULL) $(LEA_ADDRESS_C) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-lea-address: $(LEA_ADDRESS_SOURCES) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(LEA_ADDRESS_C) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-lea-address-full: $(LEA_ADDRESS_SOURCES) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(LEA_ADDRESS_FULL) -static $(LEA_ADDRESS_C) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

.PHONY: check-x64-lea-address
check-x64-lea-address: $(BUILD_DIR)/x64-lea-address $(BUILD_DIR)/x64-lea-address-full
	$(BUILD_DIR)/x64-lea-address
	$(BUILD_DIR)/x64-lea-address-full
