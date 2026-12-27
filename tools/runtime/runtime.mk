# SPDX-License-Identifier: GPL-3.0-or-later
# x86-64 programs on an ARM64 Linux host, without booting an x86 system.
#   make -f Makefile -f tools/runtime/runtime.mk BUILD_DIR=build/runtime runtime
# The same guest CPU profile as the full-system replay builds.
RUNTIME_CPU = -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT \
	-DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -DSKR_DIAGNOSTIC_PROBE_AMD64_V1 \
	-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_DENSE=1 \
	-DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 -DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_CHAIN_BLOCKS=256 -DSKR_X64_XMM_BLOCKS=1 -DSKR_X64_XMM_FLOAT_BLOCKS=1 -DSKR_X64_CHAIN_LINKS=1 -DSKR_X64_FLAG_FORWARD=1 -DSKR_X64_DEAD_STATE=1 -DSKR_AARCH64_COPYPROP=1 \
	-DSKR_NATIVE_CODE_BARE_METAL_BYTES=67108864u -DSKR_X64_PACKED_SLOTS=131072
RUNTIME_CFLAGS = -O3 -std=c11 -Wall -Wextra -Werror -Wno-maybe-uninitialized \
	-Wno-stringop-overflow -mcpu=cortex-a57 -mno-outline-atomics -ffunction-sections -fdata-sections
RUNTIME_INCLUDE = -Iinclude -Isource -Itools/linux -Itools/runtime -D_GNU_SOURCE \
	-include tests/x64_native_fixed_cache_config.h
RUNTIME_LIBS = $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a
RUNTIME_ENGINE = tools/runtime/engine.c tools/runtime/arena.c source/machine.c $(X64_TEST)
RUNTIME_HOST = tools/runtime/main.c tools/runtime/loader.c tools/runtime/syscalls.c
RUNTIME_DEPS = tools/runtime/engine.h tools/runtime/guest.h source/x64_native_fixed_cache.h $(HEADERS)
RUNTIME_CC = $(CROSS_CC) $(RUNTIME_INCLUDE) $(RUNTIME_CPU) $(RUNTIME_CFLAGS) $(RUNTIME_EXTRA)

# One static file, for systems without an ARM64 userland (the console's L4T shell).
$(BUILD_DIR)/aarch64/skrillex-run: $(RUNTIME_HOST) $(RUNTIME_ENGINE) $(RUNTIME_DEPS) $(RUNTIME_LIBS) | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) -static -flto $(filter %.c,$^) $(RUNTIME_LIBS) -Wl,--gc-sections -o "$@"
# The launcher plus a replaceable engine, for development. Build the softfloat
# libraries with -fPIC: give this BUILD_DIR its own CFLAGS=-fPIC.
$(BUILD_DIR)/aarch64/skrillex-engine.so: $(RUNTIME_ENGINE) $(RUNTIME_DEPS) $(RUNTIME_LIBS) | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) -fPIC -shared -fvisibility=hidden $(filter %.c,$^) $(RUNTIME_LIBS) -Wl,--gc-sections,-z,defs -o "$@.new"
	mv "$@.new" "$@"
$(BUILD_DIR)/aarch64/skrillex-run-dev: $(RUNTIME_HOST) source/x64_cpuid.c source/x64_mmu.c $(RUNTIME_DEPS) | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) -DSKR_RUNTIME_DYNAMIC $(filter %.c,$^) -Wl,--gc-sections -ldl -o "$@"

.PHONY: runtime runtime-dev
runtime: $(BUILD_DIR)/aarch64/skrillex-run
runtime-dev: $(BUILD_DIR)/aarch64/skrillex-run-dev $(BUILD_DIR)/aarch64/skrillex-engine.so
