# SPDX-License-Identifier: GPL-3.0-or-later

ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set; install the devkitPro switch-dev group and export DEVKITPRO)
endif

SWITCH_LIBNX ?= $(DEVKITPRO)/libnx
DEKO3D_SDK   := $(DEVKITPRO)/libnx

include $(SWITCH_LIBNX)/switch_rules

ifneq ($(strip $(SPIRV_INPUT_GLSL)),)
ifneq ($(strip $(SPIRV_COMPUTE_GLSL)),)
$(error specify one SPIR-V compute variant)
endif
TARGET        := switch_gpu_spirv_input_smoke
BUILD         := build/spirv_input
COMPUTE_SRC   := $(SPIRV_INPUT_GLSL)
SHADER_LABEL  := SPIR-V-INPUT
LOG_FILENAME  := skrillex-gpu-spirv-input-smoke.log
STORAGE_INPUT := 1
else ifneq ($(strip $(SPIRV_COMPUTE_GLSL)),)
TARGET        := switch_gpu_spirv_smoke
BUILD         := build/spirv
COMPUTE_SRC   := $(SPIRV_COMPUTE_GLSL)
SHADER_LABEL  := SPIR-V
LOG_FILENAME  := skrillex-gpu-spirv-smoke.log
STORAGE_INPUT := 0
else
TARGET        := switch_gpu_smoke
BUILD         := build
COMPUTE_SRC   := source/compute.glsl
SHADER_LABEL  := GLSL
LOG_FILENAME  := skrillex-gpu-smoke.log
STORAGE_INPUT := 0
endif
SOURCE_DIR    := source
ROMFS_DIR     := $(BUILD)/romfs
SHADER_DIR    := $(ROMFS_DIR)/shaders

OBJECT        := $(BUILD)/main.o
ELF           := $(BUILD)/$(TARGET).elf
MAP           := $(BUILD)/$(TARGET).map
NACP          := $(BUILD)/$(TARGET).nacp
NRO           := $(TARGET).nro

COMPUTE_DKSH  := $(SHADER_DIR)/compute.dksh
VERTEX_DKSH   := $(SHADER_DIR)/triangle_vsh.dksh
FRAGMENT_DKSH := $(SHADER_DIR)/triangle_fsh.dksh
SHADERS       := $(COMPUTE_DKSH) $(VERTEX_DKSH) $(FRAGMENT_DKSH)

UAM           := $(DEVKITPRO)/tools/bin/uam
NACPTOOL      := $(DEVKITPRO)/tools/bin/nacptool
ELF2NRO       := $(DEVKITPRO)/tools/bin/elf2nro

ARCH          := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
WARNINGS      := -Wall -Wextra -Wpedantic -Werror -Wconversion -Wsign-conversion -Wshadow
CFLAGS        := -std=c11 -O2 -g3 $(WARNINGS) $(ARCH) -ffunction-sections -fdata-sections \
	-D__SWITCH__ -DSKR_GPU_COMPUTE_SOURCE='"$(SHADER_LABEL)"' \
	-DSKR_GPU_LOG_FILENAME='"$(LOG_FILENAME)"' -DSKR_GPU_USE_STORAGE_INPUT=$(STORAGE_INPUT) \
	-isystem $(SWITCH_LIBNX)/include -isystem $(DEKO3D_SDK)/include
LDFLAGS       := -specs=$(SWITCH_LIBNX)/switch.specs -g $(ARCH) \
	-Wl,--gc-sections -Wl,-Map,$(MAP)
LDLIBS        := $(DEKO3D_SDK)/lib/libdeko3dd.a $(SWITCH_LIBNX)/lib/libnx.a

.PHONY: all clean tool-versions

all: $(NRO)

$(BUILD) $(SHADER_DIR):
	@mkdir -p $@

$(OBJECT): $(SOURCE_DIR)/main.c Makefile | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(ELF): $(OBJECT) $(SWITCH_LIBNX)/switch.specs
	$(CC) $(LDFLAGS) $< $(LDLIBS) -o $@

$(NACP): Makefile | $(BUILD)
	$(NACPTOOL) --create "SKRILLEX GPU Smoke ($(SHADER_LABEL))" "SKRILLEX contributors" "0.2.0" $@

$(COMPUTE_DKSH): $(COMPUTE_SRC) | $(SHADER_DIR)
	$(UAM) -s comp -o "$@" "$<"

$(VERTEX_DKSH): $(SOURCE_DIR)/triangle_vsh.glsl | $(SHADER_DIR)
	$(UAM) -s vert -o $@ $<

$(FRAGMENT_DKSH): $(SOURCE_DIR)/triangle_fsh.glsl | $(SHADER_DIR)
	$(UAM) -s frag -o $@ $<

$(NRO): $(ELF) $(NACP) $(SHADERS) Makefile
	$(ELF2NRO) $(ELF) $@ --nacp=$(NACP) --romfsdir=$(ROMFS_DIR)

tool-versions:
	@$(CC) --version | head -n 1
	@$(UAM) --version

clean:
	@rm -rf $(BUILD)
	@rm -f $(NRO)

-include $(OBJECT:.o=.d)
