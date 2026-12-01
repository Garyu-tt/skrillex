# SPDX-License-Identifier: GPL-3.0-or-later
BUILD_DIR ?= build
CPPFLAGS += -Iinclude
CFLAGS ?= -O2
WARN = -std=c11 -Wall -Wextra -Werror
PEDANTIC = $(WARN) -Wpedantic
CROSS_CC ?= aarch64-linux-gnu-gcc
QEMU_AARCH64 ?= qemu-aarch64
PYTHON ?= python3
DEVKITPRO ?= /opt/devkitpro
DEVKITA64 ?= $(DEVKITPRO)/devkitA64
SWITCH_CC = $(DEVKITA64)/bin/aarch64-none-elf-gcc
SWITCH_LIBNX = $(DEVKITPRO)/libnx
SWITCH_FLAGS = -D__SWITCH__ -DSKR_ENABLE_TRANSLATION -march=armv8-a+crc+crypto \
	-mtune=cortex-a57 -mtp=soft -fPIE -ffunction-sections -fdata-sections

HEADERS = $(wildcard include/skrillex/*.h)
CORE = source/usir.c source/x86_lift.c
OPTIMIZER = source/usir_opt.c
EMITTER = source/aarch64_emit.c
NATIVE = source/native_code.c
CACHE = source/block_cache.c
TRANSLATION = $(CORE) $(OPTIMIZER) $(EMITTER) $(NATIVE) $(CACHE) source/x86_translate.c
HOST_TESTS = legacy usir usir-opt emitter cache pipeline native translated-pe
AARCH64_TESTS = emitter native translated-pe

.PHONY: all host check check-aarch64 check-isa switch cpu-fixture switch-gpu
all: host
host: $(BUILD_DIR)/skrillex

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/aarch64:
	mkdir -p "$@"

$(BUILD_DIR)/skrillex: source/main.c $(TRANSLATION) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -DSKR_ENABLE_TRANSLATION $(filter %.c,$^) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/legacy: tests/regression.c source/main.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $< $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/usir: tests/usir_regression.c $(CORE) source/main.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(filter-out source/main.c,$(filter %.c,$^)) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/usir-opt: tests/usir_opt_regression.c source/usir.c $(OPTIMIZER) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/cache: tests/block_cache_regression.c $(CACHE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/pipeline: tests/universal_pipeline_regression.c $(CORE) $(EMITTER) $(CACHE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/emitter: tests/aarch64_emit_regression.c $(CORE) $(EMITTER) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/native: tests/native_code_regression.c $(CORE) $(EMITTER) $(NATIVE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/translated-pe: tests/translated_pe_regression.c $(TRANSLATION) source/main.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(filter-out source/main.c,$(filter %.c,$^)) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/aarch64/emitter: tests/aarch64_emit_regression.c $(CORE) $(EMITTER) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/native: tests/native_code_regression.c $(CORE) $(EMITTER) $(NATIVE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/translated-pe: tests/translated_pe_regression.c $(TRANSLATION) source/main.c $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $(filter-out source/main.c,$(filter %.c,$^)) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/aarch64/skrillex: source/main.c $(TRANSLATION) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -DSKR_ENABLE_TRANSLATION -static $(filter %.c,$^) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/SkrillexCPU-test.exe: $(BUILD_DIR)/translated-pe
	"$<" --write-pe "$@"

cpu-fixture: $(BUILD_DIR)/SkrillexCPU-test.exe

check: host $(addprefix $(BUILD_DIR)/,$(HOST_TESTS))
	"$(BUILD_DIR)/skrillex"
	@set -e; for test in $(HOST_TESTS); do "$(BUILD_DIR)/$$test"; done

check-aarch64: $(addprefix $(BUILD_DIR)/aarch64/,$(AARCH64_TESTS)) $(BUILD_DIR)/aarch64/skrillex cpu-fixture
	@set -e; for test in $(AARCH64_TESTS); do $(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/$$test"; done
	@status=0; $(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate \
		"$(BUILD_DIR)/SkrillexCPU-test.exe" > "$(BUILD_DIR)/aarch64/translated-pe.log" || status=$$?; \
		cat "$(BUILD_DIR)/aarch64/translated-pe.log"; test "$$status" = 6
	grep -Fx 'Native blocks: 4; cache hits: 1; invalidated blocks: 1' "$(BUILD_DIR)/aarch64/translated-pe.log"
	grep -Fx 'Executed guest instructions: 22' "$(BUILD_DIR)/aarch64/translated-pe.log"

check-isa:
	$(PYTHON) -B -m unittest discover -s tests/isa -p 'test_*.py'

switch: $(BUILD_DIR)/Skrillex-Universal.nro

switch-gpu:
	$(MAKE) -C experiments/switch_gpu DEVKITPRO="$(DEVKITPRO)"

$(BUILD_DIR)/Skrillex-Universal.elf: source/main.c $(TRANSLATION) $(HEADERS) | $(BUILD_DIR)
	"$(SWITCH_CC)" $(CPPFLAGS) $(CFLAGS) $(WARN) $(SWITCH_FLAGS) $(filter %.c,$^) \
		-I"$(SWITCH_LIBNX)/include" -L"$(SWITCH_LIBNX)/lib" \
		-specs="$(SWITCH_LIBNX)/switch.specs" -Wl,--gc-sections -lm -lnx -o "$@"

$(BUILD_DIR)/Skrillex-Universal.nacp: Makefile | $(BUILD_DIR)
	"$(DEVKITPRO)/tools/bin/nacptool" --create "Skrillex Universal" InfraCare 0.53.0 "$@"

$(BUILD_DIR)/Skrillex-Universal.nro: $(BUILD_DIR)/Skrillex-Universal.elf $(BUILD_DIR)/Skrillex-Universal.nacp
	"$(DEVKITPRO)/tools/bin/elf2nro" "$<" "$@" --nacp="$(word 2,$^)"
