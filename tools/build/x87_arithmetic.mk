# SPDX-License-Identifier: GPL-3.0-or-later
X87_ARITHMETIC_FLAGS = -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT
X87_ARITHMETIC_TEST = tests/x64_x87_arithmetic_regression.c $(X64_TEST)
X87_ARITHMETIC_FIXTURES = tests/x64_x87_arithmetic_opcodes.h tests/x64_x87_arithmetic_controls.h tests/x64_x87_conversion_opcodes.h tests/x64_x87_conversion_regression.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h source/x64_x87_arithmetic.h
X87_ARITHMETIC_FIXTURES += tests/x64_x87_register_opcodes.h tests/x64_x87_register_regression.h source/x64_x87_register.h
X87_ARITHMETIC_FIXTURES += tests/x64_x87_transform_opcodes.h tests/x64_x87_transform_regression.h
X87_ARITHMETIC_FIXTURES += tests/x64_x87_transcendental_opcodes.h tests/x64_x87_transcendental_regression.h

$(BUILD_DIR)/x64-x87-arithmetic: $(X87_ARITHMETIC_TEST) $(X87_ARITHMETIC_FIXTURES) $(HEADERS) $(BUILD_DIR)/libskrillex-x87-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(X87_ARITHMETIC_FLAGS) $(X87_ARITHMETIC_TEST) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-x87-arithmetic-default: $(X87_ARITHMETIC_TEST) $(X87_ARITHMETIC_FIXTURES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(X87_ARITHMETIC_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-x87-arithmetic-diagnostic-default: $(X87_ARITHMETIC_TEST) $(X87_ARITHMETIC_FIXTURES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(X87_ARITHMETIC_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-x87-arithmetic: $(X87_ARITHMETIC_TEST) $(X87_ARITHMETIC_FIXTURES) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(X87_ARITHMETIC_FLAGS) -static $(X87_ARITHMETIC_TEST) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-x87-arithmetic-default: $(X87_ARITHMETIC_TEST) $(X87_ARITHMETIC_FIXTURES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(X87_ARITHMETIC_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-x87-arithmetic-diagnostic-default: $(X87_ARITHMETIC_TEST) $(X87_ARITHMETIC_FIXTURES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(X87_ARITHMETIC_TEST) $(LDFLAGS) -o "$@"

.PHONY: check-x64-x87-arithmetic check-x64-x87-arithmetic-aarch64
check-x64-x87-arithmetic: $(BUILD_DIR)/x64-x87-arithmetic $(BUILD_DIR)/x64-x87-arithmetic-default $(BUILD_DIR)/x64-x87-arithmetic-diagnostic-default
	"$(BUILD_DIR)/x64-x87-arithmetic"
	"$(BUILD_DIR)/x64-x87-arithmetic-default"
	"$(BUILD_DIR)/x64-x87-arithmetic-diagnostic-default"

check-x64-x87-arithmetic-aarch64: $(BUILD_DIR)/aarch64/x64-x87-arithmetic $(BUILD_DIR)/aarch64/x64-x87-arithmetic-default $(BUILD_DIR)/aarch64/x64-x87-arithmetic-diagnostic-default
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-x87-arithmetic"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-x87-arithmetic-default"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-x87-arithmetic-diagnostic-default"
