# SPDX-License-Identifier: GPL-3.0-or-later
# Explicit numerical foundation only; ordinary runtime profiles are unchanged.
X87_SOFTFLOAT_ROOT = third_party/bochs-softfloat3e/ext80-upstream
X87_SOFTFLOAT_SOURCES = $(filter-out $(SOFTFLOAT_SHARED_EXT_SOURCES),$(wildcard $(X87_SOFTFLOAT_ROOT)/*.cc $(X87_SOFTFLOAT_ROOT)/8086-SSE/*.cc)) source/x87_softfloat.cc source/x87_transcendental.cc
X87_SOFTFLOAT_HEADERS = $(SOFTFLOAT_HEADERS) include/skrillex/x87_softfloat.h
X87_SOFTFLOAT_OBJECTS = $(patsubst %.cc,$(BUILD_DIR)/x87-softfloat-objects/%.o,$(X87_SOFTFLOAT_SOURCES))
X87_SOFTFLOAT_ARM_OBJECTS = $(patsubst %.cc,$(BUILD_DIR)/aarch64/x87-softfloat-objects/%.o,$(X87_SOFTFLOAT_SOURCES))

# The pinned roundToInt source intentionally falls from nearest-even into
# nearest-away after excluding the exact half case. Keep its bytes intact;
# scope the warning accommodation to that vendor translation unit only.
$(BUILD_DIR)/x87-softfloat-objects/$(X87_SOFTFLOAT_ROOT)/extF80_roundToInt.o \
$(BUILD_DIR)/aarch64/x87-softfloat-objects/$(X87_SOFTFLOAT_ROOT)/extF80_roundToInt.o: X87_VENDOR_WARNING = -Wno-implicit-fallthrough

$(BUILD_DIR)/x87-softfloat-objects/%.o: %.cc $(X87_SOFTFLOAT_HEADERS)
	@mkdir -p "$(@D)"
	$(CXX) $(CXXFLAGS) $(SOFTFLOAT_FLAGS) $(X87_VENDOR_WARNING) -c "$<" -o "$@"

$(BUILD_DIR)/aarch64/x87-softfloat-objects/%.o: %.cc $(X87_SOFTFLOAT_HEADERS)
	@mkdir -p "$(@D)"
	$(CROSS_CXX) $(CXXFLAGS) $(SOFTFLOAT_FLAGS) $(X87_VENDOR_WARNING) -c "$<" -o "$@"

$(BUILD_DIR)/libskrillex-x87-softfloat.a: $(X87_SOFTFLOAT_OBJECTS) $(SOFTFLOAT_OBJECTS)
	$(AR) rcs "$@" $^

$(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a: $(X87_SOFTFLOAT_ARM_OBJECTS) $(SOFTFLOAT_ARM_OBJECTS)
	$(CROSS_AR) rcs "$@" $^

$(BUILD_DIR)/x87-softfloat-regression.o: tests/x87_softfloat_regression.c $(X87_SOFTFLOAT_HEADERS) source/linux_direct_sha256.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -pthread -c "$<" -o "$@"

$(BUILD_DIR)/aarch64/x87-softfloat-regression.o: tests/x87_softfloat_regression.c $(X87_SOFTFLOAT_HEADERS) source/linux_direct_sha256.h | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -pthread -c "$<" -o "$@"

$(BUILD_DIR)/x87-softfloat: $(BUILD_DIR)/x87-softfloat-regression.o $(BUILD_DIR)/libskrillex-x87-softfloat.a
	$(CC) -pthread $^ $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x87-softfloat: $(BUILD_DIR)/aarch64/x87-softfloat-regression.o $(BUILD_DIR)/aarch64/libskrillex-x87-softfloat.a
	$(CROSS_CC) -static -pthread $^ $(LDFLAGS) -o "$@"

.PHONY: check-x87-softfloat check-x87-softfloat-oracle check-x87-softfloat-aarch64
check-x87-softfloat: $(BUILD_DIR)/x87-softfloat
	$(PYTHON) tools/verify_x87_softfloat_vendor.py
	"$<" --expect=`cat tests/fixtures/x87_softfloat_oracle_sha256.txt`

check-x87-softfloat-oracle: $(BUILD_DIR)/x87-softfloat
	$(PYTHON) tools/verify_x87_softfloat_vendor.py
	"$<" --oracle --expect=`cat tests/fixtures/x87_softfloat_oracle_sha256.txt`

check-x87-softfloat-aarch64: $(BUILD_DIR)/aarch64/x87-softfloat
	$(PYTHON) tools/verify_x87_softfloat_vendor.py
	$(QEMU_AARCH64) "$<" --expect=`cat tests/fixtures/x87_softfloat_oracle_sha256.txt`
