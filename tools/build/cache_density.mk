# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit future-candidate controls. No default/runtime target selects DENSE.
CACHE_DENSITY_FLAGS = -D_GNU_SOURCE -Isource -include tests/x64_native_fixed_cache_config.h -DSKR_X64_FIXED_CACHE_2WAY=1 -UNDEBUG $(STOCK_CPU_INIT_PROBE_FLAGS) $(LD16_WINDOW_FLAGS) -ffunction-sections -fdata-sections
CACHE_DENSITY_LAYOUT = tests/x64_fixed_cache_density_layout.c source/usir.c source/x64_lift.c source/aarch64_emit.c
CACHE_DENSITY_NATIVE = tests/x64_native_fixed_cache_density.c $(X64_NATIVE_BORROWED_TEST) source/native_code.c
CACHE_DENSITY_HEADERS = source/x64_native_fixed_cache.h source/x64_native_fixed_cache_dense.h tests/x64_native_fixed_cache_config.h tests/x64_native_fixed_cache_collisions.c tests/x64_paged_regression.c $(HEADERS)
CACHE_DENSITY_WRAP = -Wl,--wrap=skr_aarch64_emit_machine -Wl,--gc-sections

$(BUILD_DIR)/cache-density-layout-wide: $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_WRAP) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/cache-density-layout-dense: $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_WRAP) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/cache-density-wide: $(CACHE_DENSITY_NATIVE) $(CACHE_DENSITY_HEADERS) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) $(CACHE_DENSITY_NATIVE) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a $(CACHE_DENSITY_WRAP) $(LDFLAGS) -pthread -o "$@"

$(BUILD_DIR)/cache-density-dense: $(CACHE_DENSITY_NATIVE) $(CACHE_DENSITY_HEADERS) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 $(CACHE_DENSITY_NATIVE) $(BUILD_DIR)/libskrillex-x87-softfloat.a $(BUILD_DIR)/libskrillex-softfloat.a $(CACHE_DENSITY_WRAP) $(LDFLAGS) -pthread -o "$@"

$(BUILD_DIR)/aarch64/cache-density-layout-wide: $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) -mcpu=cortex-a57 -mno-outline-atomics -static $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_WRAP) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/cache-density-layout-dense: $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 -mcpu=cortex-a57 -mno-outline-atomics -static $(CACHE_DENSITY_LAYOUT) $(CACHE_DENSITY_WRAP) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/cache-density-wide: $(CACHE_DENSITY_NATIVE) $(CACHE_DENSITY_HEADERS) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) -mcpu=cortex-a57 -mno-outline-atomics -static $(CACHE_DENSITY_NATIVE) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(CACHE_DENSITY_WRAP) $(LDFLAGS) -pthread -o "$@"

$(BUILD_DIR)/aarch64/cache-density-dense: $(CACHE_DENSITY_NATIVE) $(CACHE_DENSITY_HEADERS) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(CACHE_DENSITY_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 -mcpu=cortex-a57 -mno-outline-atomics -static $(CACHE_DENSITY_NATIVE) $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(CACHE_DENSITY_WRAP) $(LDFLAGS) -pthread -o "$@"

.PHONY: check-cache-density-host check-cache-density-aarch64
check-cache-density-host: $(BUILD_DIR)/cache-density-layout-wide $(BUILD_DIR)/cache-density-layout-dense $(BUILD_DIR)/cache-density-wide $(BUILD_DIR)/cache-density-dense
	$(BUILD_DIR)/cache-density-layout-wide
	$(BUILD_DIR)/cache-density-layout-dense
	$(BUILD_DIR)/cache-density-wide
	$(BUILD_DIR)/cache-density-dense

QEMU_AARCH64 ?= qemu-aarch64
check-cache-density-aarch64: $(BUILD_DIR)/aarch64/cache-density-layout-wide $(BUILD_DIR)/aarch64/cache-density-layout-dense $(BUILD_DIR)/aarch64/cache-density-wide $(BUILD_DIR)/aarch64/cache-density-dense
	timeout 60 $(QEMU_AARCH64) -cpu cortex-a57 $(BUILD_DIR)/aarch64/cache-density-layout-wide
	timeout 60 $(QEMU_AARCH64) -cpu cortex-a57 $(BUILD_DIR)/aarch64/cache-density-layout-dense
	timeout 60 $(QEMU_AARCH64) -cpu cortex-a57 $(BUILD_DIR)/aarch64/cache-density-wide
	timeout 60 $(QEMU_AARCH64) -cpu cortex-a57 $(BUILD_DIR)/aarch64/cache-density-dense
