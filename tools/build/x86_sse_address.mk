# SPDX-License-Identifier: GPL-3.0-or-later
SSE_ADDRESS_TEST = tests/x64_sse_address_fault_regression.c $(X64_TEST)

$(BUILD_DIR)/x64-sse-address: $(SSE_ADDRESS_TEST) $(SSE_APPROX_DEPS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(SSE_APPROX_FLAGS) -DSKR_DIAGNOSTIC_SSE_UNMASKED $(SSE_ADDRESS_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-sse-address-masked: $(SSE_ADDRESS_TEST) $(SSE_APPROX_DEPS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(SSE_APPROX_FLAGS) $(SSE_ADDRESS_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-sse-address-default: $(SSE_ADDRESS_TEST) $(SSE_APPROX_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(SSE_ADDRESS_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-address: $(SSE_ADDRESS_TEST) $(SSE_APPROX_DEPS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(SSE_APPROX_FLAGS) -DSKR_DIAGNOSTIC_SSE_UNMASKED -static $(SSE_ADDRESS_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

.PHONY: check-x64-sse-address
check-x64-sse-address: $(BUILD_DIR)/x64-sse-address $(BUILD_DIR)/x64-sse-address-masked $(BUILD_DIR)/x64-sse-address-default
	"$(BUILD_DIR)/x64-sse-address"
	"$(BUILD_DIR)/x64-sse-address-masked"
	"$(BUILD_DIR)/x64-sse-address-default"
