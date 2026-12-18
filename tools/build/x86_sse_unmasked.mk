# SPDX-License-Identifier: GPL-3.0-or-later
SSE_UNMASKED_FLAGS = $(SSE_SOFTFLOAT_FLAGS) -DSKR_DIAGNOSTIC_SSE_UNMASKED
SSE_UNMASKED_TEST = tests/x64_sse_unmasked_regression.c $(X64_TEST)
SSE_COMPARE_TEST = tests/x64_sse_compare_regression.c $(X64_TEST)
SSE_CONVERT_TEST = tests/x64_sse_convert_regression.c $(X64_TEST)
SSE_PACKED_CONVERT_TEST = tests/x64_sse_packed_convert_regression.c $(X64_TEST)

$(BUILD_DIR)/x64-sse-packed-convert: $(SSE_PACKED_CONVERT_TEST) tests/x64_sse_unmasked_regression.c $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) $(SSE_PACKED_CONVERT_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-packed-convert: $(SSE_PACKED_CONVERT_TEST) tests/x64_sse_unmasked_regression.c $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) -static $(SSE_PACKED_CONVERT_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

.PHONY: check-x64-sse-packed-convert check-x64-sse-packed-convert-aarch64
check-x64-sse-packed-convert: $(BUILD_DIR)/x64-sse-packed-convert
	"$<" "$$(cat tests/fixtures/x64_sse_packed_convert_sha256.txt)"

check-x64-sse-packed-convert-aarch64: $(BUILD_DIR)/aarch64/x64-sse-packed-convert
	$(QEMU_AARCH64) "$<" "$$(cat tests/fixtures/x64_sse_packed_convert_sha256.txt)"

$(BUILD_DIR)/x64-sse-convert: $(SSE_CONVERT_TEST) tests/x64_sse_unmasked_regression.c $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) $(SSE_CONVERT_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-convert: $(SSE_CONVERT_TEST) tests/x64_sse_unmasked_regression.c $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) -static $(SSE_CONVERT_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

.PHONY: check-x64-sse-convert check-x64-sse-convert-aarch64
check-x64-sse-convert: $(BUILD_DIR)/x64-sse-convert
	$(PYTHON) tools/verify_sse_softfloat_vendor.py
	"$<" "$$(cat tests/fixtures/x64_sse_convert_sha256.txt)"

check-x64-sse-convert-aarch64: $(BUILD_DIR)/aarch64/x64-sse-convert
	$(PYTHON) tools/verify_sse_softfloat_vendor.py
	$(QEMU_AARCH64) "$<" "$$(cat tests/fixtures/x64_sse_convert_sha256.txt)"

$(BUILD_DIR)/x64-sse-compare: $(SSE_COMPARE_TEST) tests/x64_sse_unmasked_regression.c $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) $(SSE_COMPARE_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-compare: $(SSE_COMPARE_TEST) tests/x64_sse_unmasked_regression.c $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) -static $(SSE_COMPARE_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

.PHONY: check-x64-sse-compare
check-x64-sse-compare: $(BUILD_DIR)/x64-sse-compare
	$(PYTHON) tools/verify_sse_softfloat_vendor.py
	"$<" "$$(cat tests/fixtures/x64_sse_compare_sha256.txt)"

.PHONY: check-x64-sse-compare-aarch64
check-x64-sse-compare-aarch64: $(BUILD_DIR)/aarch64/x64-sse-compare
	$(PYTHON) tools/verify_sse_softfloat_vendor.py
	$(QEMU_AARCH64) "$<" "$$(cat tests/fixtures/x64_sse_compare_sha256.txt)"

$(BUILD_DIR)/x64-sse-unmasked: $(SSE_UNMASKED_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) $(SSE_UNMASKED_TEST) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-unmasked: $(SSE_UNMASKED_TEST) $(SSE_SOFTFLOAT_FIXTURES) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(SSE_UNMASKED_FLAGS) -static $(SSE_UNMASKED_TEST) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

.PHONY: check-x64-sse-unmasked check-x64-sse-unmasked-aarch64
check-x64-sse-unmasked: $(BUILD_DIR)/x64-sse-unmasked
	"$<" "$$(cat tests/fixtures/x64_sse_unmasked_sha256.txt)"

check-x64-sse-unmasked-aarch64: $(BUILD_DIR)/aarch64/x64-sse-unmasked
	$(QEMU_AARCH64) "$<" "$$(cat tests/fixtures/x64_sse_unmasked_sha256.txt)"

# Separate runtime targets retain the historical masked target's behavior.
$(BUILD_DIR)/ld16-reference-sse-unmasked: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED $(filter %.c,$^) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/ld16-fixed-replay-sse-unmasked: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(X64_TEST) $(LD16_FIXED) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -static $(filter %.c,$^) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"
