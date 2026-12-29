# SPDX-License-Identifier: GPL-3.0-or-later
# x86-64 programs on an ARM64 Linux host, without booting an x86 system.
#   make -f Makefile -f tools/runtime/runtime.mk BUILD_DIR=build/runtime runtime
# The same guest CPU profile as the full-system replay builds.
RUNTIME_CPU = -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_X87_SOFTFLOAT \
	-DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -DSKR_DIAGNOSTIC_SSE_UNMASKED -DSKR_DIAGNOSTIC_PROBE_AMD64_V1 \
	-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_DENSE=1 \
	-DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 -DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_CHAIN_BLOCKS=256 -DSKR_X64_XMM_BLOCKS=1 -DSKR_X64_XMM_FLOAT_BLOCKS=1 -DSKR_X64_CHAIN_LINKS=1 -DSKR_X64_FLAG_FORWARD=1 -DSKR_X64_DEAD_STATE=1 -DSKR_USIR_TRUSTED_PASSES=1 -DSKR_AARCH64_COPYPROP=1 -DSKR_X64_SERIALIZED_GUEST=1 -DSKR_X64_FLAG_ELIDE=1 -DSKR_AARCH64_STATIC_REGS=1 -DSKR_AARCH64_GROUP_ACCESS=1 -DSKR_X64_DIRECT_LINKS=1 -DSKR_X64_LAZY_FLAGS=1 -DSKR_X64_SYSCALL_EXIT=1 -DSKR_X64_STRING_EXITS=1 -DSKR_AARCH64_ALIGN_TARGETS=1 \
	-DSKR_NATIVE_CODE_BARE_METAL_BYTES=67108864u -DSKR_X64_PACKED_SLOTS=131072
RUNTIME_CFLAGS = -O3 -std=c11 -Wall -Wextra -Werror -Wno-maybe-uninitialized \
	-Wno-stringop-overflow -mcpu=cortex-a57 -mno-outline-atomics -ffunction-sections -fdata-sections
RUNTIME_INCLUDE = -Iinclude -Isource -Itools/linux -Itools/runtime -D_GNU_SOURCE \
	-include tests/x64_native_fixed_cache_config.h
RUNTIME_LIBS = $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a $(BUILD_DIR)/aarch64/libskrillex-softfloat.a
RUNTIME_ENGINE = tools/runtime/engine.c tools/runtime/arena.c source/machine.c $(X64_TEST)
RUNTIME_HOST = tools/runtime/main.c tools/runtime/loader.c tools/runtime/syscalls.c tools/runtime/threads.c tools/runtime/signals.c
RUNTIME_LOADER = tools/runtime/core_load.c
RUNTIME_DEPS = tools/runtime/engine.h tools/runtime/core.h tools/runtime/guest.h source/x64_native_fixed_cache.h $(HEADERS)
RUNTIME_CC = $(CROSS_CC) $(RUNTIME_INCLUDE) $(RUNTIME_CPU) $(RUNTIME_CFLAGS) $(RUNTIME_EXTRA)

# One static file, for systems without an ARM64 userland (the console's L4T shell).
$(BUILD_DIR)/aarch64/skrillex-run: $(RUNTIME_HOST) $(RUNTIME_LOADER) $(RUNTIME_ENGINE) $(RUNTIME_DEPS) $(RUNTIME_LIBS) | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) -static -pthread -flto $(filter %.c,$^) $(RUNTIME_LIBS) -Wl,--gc-sections -o "$@"
# The launcher plus a replaceable engine, for development. Build the softfloat
# libraries with -fPIC: give this BUILD_DIR its own CFLAGS=-fPIC.
$(BUILD_DIR)/aarch64/skrillex-engine.so: $(RUNTIME_ENGINE) $(RUNTIME_DEPS) $(RUNTIME_LIBS) | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) -fPIC -shared -fvisibility=hidden $(filter %.c,$^) $(RUNTIME_LIBS) -Wl,--gc-sections,-z,defs -o "$@.new"
	mv "$@.new" "$@"
$(BUILD_DIR)/aarch64/skrillex-run-dev: $(RUNTIME_HOST) source/x64_cpuid.c source/x64_mmu.c $(RUNTIME_DEPS) | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) -pthread -DSKR_RUNTIME_DYNAMIC $(filter %.c,$^) -Wl,--gc-sections -ldl -o "$@"

.PHONY: runtime runtime-dev
runtime: $(BUILD_DIR)/aarch64/skrillex-run
runtime-dev: $(BUILD_DIR)/aarch64/skrillex-run-dev $(BUILD_DIR)/aarch64/skrillex-engine.so

# The translator alone, as an image with nothing left to resolve (core.h). The
# x86 loaders are not part of it. Not -ffreestanding: that would turn every
# fixed-size memcpy and memcmp into a call; --no-undefined still holds.
RUNTIME_CORE = tools/runtime/core.c tools/runtime/engine.c source/machine.c \
	$(filter-out source/x64_aot.c source/pe64_image.c source/elf64_image.c,$(X64_TEST))
CORE_CFLAGS = -fPIE -fvisibility=hidden -fno-stack-protector \
	-U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-DSKR_CORE_IMAGE=1
$(BUILD_DIR)/aarch64/core_string.o: tools/runtime/core_string.c | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) $(CORE_CFLAGS) -fno-tree-loop-distribute-patterns -fno-lto -c $< -o "$@"
$(BUILD_DIR)/aarch64/skrillex-core.elf: $(RUNTIME_CORE) $(RUNTIME_DEPS) tools/runtime/core.h \
		$(BUILD_DIR)/aarch64/core_string.o $(RUNTIME_LIBS) | $(BUILD_DIR)/aarch64
	$(RUNTIME_CC) $(CORE_CFLAGS) -flto -nostdlib -static-pie $(filter %.c %.o,$^) $(RUNTIME_LIBS) -lgcc \
		-Wl,--gc-sections,--no-undefined,-e,skr_core_entry,-z,noexecstack,-z,max-page-size=4096 -o "$@"
.PHONY: runtime-core
runtime-core: $(BUILD_DIR)/aarch64/skrillex-core.elf
# Nothing unresolved, nothing but relative relocations, nothing writable and executable.
.PHONY: check-runtime-core
check-runtime-core: $(BUILD_DIR)/aarch64/skrillex-core.elf
	test -z "$$($(CROSS_NM) -u $<)"
	! $(CROSS_READELF) -rW $< | grep R_AARCH64_ | grep -v R_AARCH64_RELATIVE
	! $(CROSS_READELF) -lW $< | grep -E 'LOAD .* RWE '
