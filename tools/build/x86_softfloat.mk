# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit foundation targets; not linked into guest execution or CPUID yet.
CROSS_CXX ?= aarch64-linux-gnu-g++
AR ?= ar
CROSS_AR ?= aarch64-linux-gnu-ar
SOFTFLOAT_ROOT = third_party/bochs-softfloat3e/upstream
SOFTFLOAT_SOURCES = $(wildcard $(SOFTFLOAT_ROOT)/*.cc $(SOFTFLOAT_ROOT)/8086-SSE/*.cc) source/x86_softfloat.cc
SOFTFLOAT_SOURCES += $(wildcard third_party/bochs-softfloat3e/sse-upstream/*.cc)
SOFTFLOAT_SHARED_EXT_SOURCES = third_party/bochs-softfloat3e/ext80-upstream/s_roundToI32.cc \
	third_party/bochs-softfloat3e/ext80-upstream/s_roundToI64.cc \
	third_party/bochs-softfloat3e/ext80-upstream/8086-SSE/s_commonNaNToF32UI.cc \
	third_party/bochs-softfloat3e/ext80-upstream/8086-SSE/s_commonNaNToF64UI.cc
SOFTFLOAT_SOURCES += $(SOFTFLOAT_SHARED_EXT_SOURCES)
SOFTFLOAT_HEADERS = $(wildcard $(SOFTFLOAT_ROOT)/include/*.h) source/x86_softfloat_config/config.h include/skrillex/x86_softfloat.h
SOFTFLOAT_FLAGS = -std=c++17 -Wall -Wextra -Werror -Wpedantic \
	-fno-exceptions -fno-rtti -ffreestanding -fno-threadsafe-statics \
	-fno-unwind-tables -fno-asynchronous-unwind-tables \
	-Iinclude -Isource/x86_softfloat_config -I$(SOFTFLOAT_ROOT)/include
SOFTFLOAT_OBJECTS = $(patsubst %.cc,$(BUILD_DIR)/softfloat/%.o,$(SOFTFLOAT_SOURCES))
SOFTFLOAT_ARM_OBJECTS = $(patsubst %.cc,$(BUILD_DIR)/aarch64/softfloat/%.o,$(SOFTFLOAT_SOURCES))

$(BUILD_DIR)/softfloat/%.o: %.cc $(SOFTFLOAT_HEADERS)
	@mkdir -p "$(@D)"
	$(CXX) $(CXXFLAGS) $(SOFTFLOAT_FLAGS) -c "$<" -o "$@"

$(BUILD_DIR)/aarch64/softfloat/%.o: %.cc $(SOFTFLOAT_HEADERS)
	@mkdir -p "$(@D)"
	$(CROSS_CXX) $(CXXFLAGS) $(SOFTFLOAT_FLAGS) -c "$<" -o "$@"

$(BUILD_DIR)/libskrillex-softfloat.a: $(SOFTFLOAT_OBJECTS)
	$(AR) rcs "$@" $^

$(BUILD_DIR)/aarch64/libskrillex-softfloat.a: $(SOFTFLOAT_ARM_OBJECTS)
	$(CROSS_AR) rcs "$@" $^

$(BUILD_DIR)/softfloat-regression.o: tests/x86_softfloat_regression.c $(SOFTFLOAT_HEADERS) source/linux_direct_sha256.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -pthread -c "$<" -o "$@"

$(BUILD_DIR)/aarch64/softfloat-regression.o: tests/x86_softfloat_regression.c $(SOFTFLOAT_HEADERS) source/linux_direct_sha256.h | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -pthread -c "$<" -o "$@"

# Link with the C driver to detect any accidental C++ runtime dependency.
$(BUILD_DIR)/x86-softfloat: $(BUILD_DIR)/softfloat-regression.o $(BUILD_DIR)/libskrillex-softfloat.a
	$(CC) -pthread $^ $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x86-softfloat: $(BUILD_DIR)/aarch64/softfloat-regression.o $(BUILD_DIR)/aarch64/libskrillex-softfloat.a
	$(CROSS_CC) -static -pthread $^ $(LDFLAGS) -o "$@"

.PHONY: check-x86-softfloat check-x86-softfloat-oracle check-x86-softfloat-aarch64
check-x86-softfloat: $(BUILD_DIR)/x86-softfloat
	$(PYTHON) tools/verify_softfloat_vendor.py
	"$<" --expect=`cat tests/fixtures/x86_softfloat_oracle_sha256.txt`

check-x86-softfloat-oracle: $(BUILD_DIR)/x86-softfloat
	$(PYTHON) tools/verify_softfloat_vendor.py
	"$<" --oracle --expect=`cat tests/fixtures/x86_softfloat_oracle_sha256.txt`

check-x86-softfloat-aarch64: $(BUILD_DIR)/aarch64/x86-softfloat
	$(PYTHON) tools/verify_softfloat_vendor.py
	$(QEMU_AARCH64) "$<" --expect=`cat tests/fixtures/x86_softfloat_oracle_sha256.txt`
