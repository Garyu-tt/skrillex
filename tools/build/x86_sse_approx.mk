# SPDX-License-Identifier: GPL-3.0-or-later
SSE_APPROX_TEST = tests/x64_sse_approx_regression.c $(X64_TEST)
SSE_APPROX_DEPS = tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(HEADERS)
SSE_APPROX_FLAGS = -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT

$(BUILD_DIR)/x64-sse-approx: $(SSE_APPROX_TEST) $(SSE_APPROX_DEPS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(SSE_APPROX_FLAGS) -DSKR_DIAGNOSTIC_SSE_UNMASKED $(SSE_APPROX_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/x64-sse-approx-masked: $(SSE_APPROX_TEST) $(SSE_APPROX_DEPS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(SSE_APPROX_FLAGS) $(SSE_APPROX_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/x64-sse-approx-default: $(SSE_APPROX_TEST) $(SSE_APPROX_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(SSE_APPROX_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-sse-approx-diagnostic-default: $(SSE_APPROX_TEST) $(SSE_APPROX_DEPS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(SSE_APPROX_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-approx: $(SSE_APPROX_TEST) $(SSE_APPROX_DEPS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(SSE_APPROX_FLAGS) -DSKR_DIAGNOSTIC_SSE_UNMASKED -static $(SSE_APPROX_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-approx-masked: $(SSE_APPROX_TEST) $(SSE_APPROX_DEPS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(SSE_APPROX_FLAGS) -static $(SSE_APPROX_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -lm -o "$@"

.PHONY: check-x64-sse-approx
check-x64-sse-approx: $(BUILD_DIR)/x64-sse-approx $(BUILD_DIR)/x64-sse-approx-masked $(BUILD_DIR)/x64-sse-approx-default $(BUILD_DIR)/x64-sse-approx-diagnostic-default
	$(PYTHON) tools/verify_softfloat_vendor.py
	"$(BUILD_DIR)/x64-sse-approx"
	"$(BUILD_DIR)/x64-sse-approx-masked"
	"$(BUILD_DIR)/x64-sse-approx-default"
	"$(BUILD_DIR)/x64-sse-approx-diagnostic-default"
