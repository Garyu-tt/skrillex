# SPDX-License-Identifier: GPL-3.0-or-later

ifeq ($(strip $(DEVKITPRO)),)
$(error DEVKITPRO is not set; install the devkitPro switch-dev group and export DEVKITPRO)
endif

include $(DEVKITPRO)/libnx/switch_rules

TARGET        := switch_gpu_smoke
BUILD         := build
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
	-D__SWITCH__ -isystem $(DEVKITPRO)/libnx/include
LDFLAGS       := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) \
	-Wl,--gc-sections -Wl,-Map,$(MAP)
LDLIBS        := -L$(DEVKITPRO)/libnx/lib -ldeko3dd -lnx

.PHONY: all clean tool-versions

all: $(NRO)

$(BUILD) $(SHADER_DIR):
	@mkdir -p $@

$(OBJECT): $(SOURCE_DIR)/main.c Makefile | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(ELF): $(OBJECT)
	$(CC) $(LDFLAGS) $< $(LDLIBS) -o $@

$(NACP): Makefile | $(BUILD)
	$(NACPTOOL) --create "SKRILLEX GPU Smoke" "SKRILLEX contributors" "0.1.0" $@

$(COMPUTE_DKSH): $(SOURCE_DIR)/compute.glsl | $(SHADER_DIR)
	$(UAM) -s comp -o $@ $<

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
