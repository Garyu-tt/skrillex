# SPDX-License-Identifier: GPL-3.0-or-later
SSE_SOFTFLOAT_FLAGS = -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT
SSE_SOFTFLOAT_FIXTURES = tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h tests/fixtures/x64_sse_softfloat_sha256.txt source/linux_direct_sha256.h
SSE_SOFTFLOAT_TEST = tests/x64_sse_softfloat_regression.c $(X64_TEST)

$(BUILD_DIR)/x64-sse-softfloat: $(SSE_SOFTFLOAT_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_SOFTFLOAT_FLAGS) $(SSE_SOFTFLOAT_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-sse-softfloat-default: $(SSE_SOFTFLOAT_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(SSE_SOFTFLOAT_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-sse-softfloat-diagnostic-default: $(SSE_SOFTFLOAT_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(SSE_SOFTFLOAT_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-softfloat: $(SSE_SOFTFLOAT_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_SOFTFLOAT_FLAGS) -static $(SSE_SOFTFLOAT_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-softfloat-default: $(SSE_SOFTFLOAT_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(SSE_SOFTFLOAT_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-softfloat-diagnostic-default: $(SSE_SOFTFLOAT_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(SSE_SOFTFLOAT_TEST) $(LDFLAGS) -o "$@"

.PHONY: check-x64-sse-softfloat check-x64-sse-softfloat-aarch64
check-x64-sse-softfloat: $(BUILD_DIR)/x64-sse-softfloat $(BUILD_DIR)/x64-sse-softfloat-default $(BUILD_DIR)/x64-sse-softfloat-diagnostic-default
	$(PYTHON) tools/verify_softfloat_vendor.py
	"$(BUILD_DIR)/x64-sse-softfloat" "$$(cat tests/fixtures/x64_sse_softfloat_sha256.txt)"
	"$(BUILD_DIR)/x64-sse-softfloat-default"
	"$(BUILD_DIR)/x64-sse-softfloat-diagnostic-default"

check-x64-sse-softfloat-aarch64: $(BUILD_DIR)/aarch64/x64-sse-softfloat $(BUILD_DIR)/aarch64/x64-sse-softfloat-default $(BUILD_DIR)/aarch64/x64-sse-softfloat-diagnostic-default
	$(PYTHON) tools/verify_softfloat_vendor.py
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-sse-softfloat" "$$(cat tests/fixtures/x64_sse_softfloat_sha256.txt)"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-sse-softfloat-default"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-sse-softfloat-diagnostic-default"

# Runtime builds are separate targets; no existing source list gains a feature.
$(BUILD_DIR)/ld16-reference-softfloat: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT $(filter %.c,$^) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/ld16-fixed-replay-softfloat: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(X64_TEST) $(LD16_FIXED) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -static $(filter %.c,$^) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"
