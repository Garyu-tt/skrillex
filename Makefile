# SPDX-License-Identifier: GPL-3.0-or-later
BUILD_DIR ?= build
CPPFLAGS += -Iinclude
CFLAGS ?= -O2
CXXFLAGS ?= -O2
WARN = -std=c11 -Wall -Wextra -Werror
PEDANTIC = $(WARN) -Wpedantic
CXXWARN = -std=c++17 -Wall -Wextra -Werror -Wpedantic
CROSS_CC ?= aarch64-linux-gnu-gcc
CROSS_NM ?= aarch64-linux-gnu-nm
CROSS_OBJDUMP ?= aarch64-linux-gnu-objdump
CROSS_OBJCOPY ?= aarch64-linux-gnu-objcopy
CROSS_READELF ?= aarch64-linux-gnu-readelf
NM ?= nm
QEMU_AARCH64 ?= qemu-aarch64
PYTHON ?= python3
SHA256SUM ?= sha256sum
SPIRV_AS ?= spirv-as
SPIRV_VAL ?= spirv-val
SPIRV_COMPUTE_GLSL ?= $(BUILD_DIR)/shader/storage-arithmetic.glsl
SPIRV_INPUT_GLSL ?= $(BUILD_DIR)/shader/storage-input-arithmetic.glsl
DEVKITPRO ?= /opt/devkitpro
DEVKITA64 ?= $(DEVKITPRO)/devkitA64
SWITCH_CC = $(DEVKITA64)/bin/aarch64-none-elf-gcc
SWITCH_LIBNX ?= $(DEVKITPRO)/libnx
SWITCH_FLAGS = -D__SWITCH__ -DSKR_ENABLE_TRANSLATION -march=armv8-a+crc+crypto \
	-mtune=cortex-a57 -mtp=soft -fPIE -ffunction-sections -fdata-sections

HEADERS = $(wildcard include/skrillex/*.h) source/x64_mmu_internal.h source/x64_lift_internal.h source/x64_mmx_alu.h source/x64_sse_integer.h source/x64_x87_values.h source/x64_x87_arithmetic.h source/x64_x87_register.h
CORE = source/usir.c source/x86_lift.c
OPTIMIZER = source/usir_opt.c
EMITTER = source/aarch64_emit.c
NATIVE = source/native_code.c
CACHE = source/block_cache.c
TRANSLATION = $(CORE) $(OPTIMIZER) $(EMITTER) $(NATIVE) $(CACHE) source/x86_translate.c
MACHINE = source/machine.c
VIRTIO_SPLIT = source/virtio_split.c $(MACHINE)
VIRTIO_BLOCK = source/virtio_block.c $(VIRTIO_SPLIT)
VIRTIO_MMIO = source/virtio_mmio.c $(VIRTIO_BLOCK)
VIRTIO_GPU = source/virtio_gpu.c $(VIRTIO_MMIO)
# Optional upstream renderer adapter; the portable device has no GL dependency.
VIRGL_CPPFLAGS ?= $(shell pkg-config --cflags virglrenderer epoxy 2>/dev/null)
VIRGL_LDLIBS ?= $(shell pkg-config --libs virglrenderer epoxy 2>/dev/null)
VIRTIO_INPUT = source/virtio_input.c $(VIRTIO_MMIO)
EVDEV_INPUT = tools/linux/evdev_input.c tools/linux/evdev_input.h $(VIRTIO_INPUT)
LIBEVDEV_CFLAGS ?= $(shell pkg-config --cflags libevdev)
LIBEVDEV_LIBS ?= $(shell pkg-config --libs libevdev)
X64_MMU = source/x64_mmu.c $(MACHINE)
X64_LAPIC = source/x64_lapic.c
X64_PCI_CONFIG = source/x64_pci_config.c
X64_INTERRUPT = source/x64_interrupt.c $(X64_LAPIC) $(X64_MMU)
X64_LEGACY_IRQ = source/x64_pic8259.c source/x64_pit8254.c
X64_UART = source/x64_uart16550.c
X64_RTC = source/x64_rtc.c
X64_AOT = source/x64_aot.c source/x64_lift.c source/usir.c $(OPTIMIZER) $(EMITTER)
X64_SYSCALL = source/x64_syscall.c
X64_CPUID = source/x64_cpuid.c
X64 = source/x64_lift.c source/x64_run.c source/x64_aot.c source/pe64_image.c source/elf64_image.c $(X64_INTERRUPT) $(X64_SYSCALL) $(X64_CPUID)
X64_TEST = source/usir.c $(OPTIMIZER) $(EMITTER) $(NATIVE) $(CACHE) $(X64)
X64_NATIVE_BORROWED_TEST = source/usir.c $(EMITTER) $(CACHE) \
	$(filter-out source/x64_aot.c source/pe64_image.c source/elf64_image.c,$(X64))
X64_NATIVE_BORROWED_FLAGS = -D_GNU_SOURCE \
	-include tests/x64_native_borrowed_config.h -ffreestanding -fno-builtin \
	-ffunction-sections -fdata-sections
X64_NATIVE_BORROWED_FREESTANDING_FLAGS = -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 \
	-DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_REFERENCE_BORROWED=1 \
	-DSKR_X64_CACHE_ENTRIES=0 -DSKR_USIR_NO_HEAP=1 \
	-DSKR_BLOCK_CACHE_NO_HEAP=1 -DSKR_NATIVE_CODE_BARE_METAL=1 \
	-DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u \
	-DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u \
	-DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u \
	-ffreestanding -fno-builtin -ffunction-sections -fdata-sections \
	-fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-mgeneral-regs-only -mstrict-align -fno-tree-vectorize
LINUX_BZIMAGE = source/linux_bzimage.c
LINUX_KERNEL_ELF = source/linux_kernel_elf.c $(MACHINE)
REPLAY_KERNEL_ZSTD = tools/linux/replay_kernel_zstd.c tools/linux/replay_kernel_zstd.h source/linux_direct_sha256.h $(LINUX_KERNEL_ELF)
ZSTD_CFLAGS ?=
ZSTD_LIBS ?= -lzstd
LINUX_DIRECT_DEFINES = -DSKR_X64_CACHE_ENTRIES=0 -DSKR_X64_REFERENCE_BORROWED=1 \
	-DSKR_X64_REFERENCE_ONLY=1 -DSKR_USIR_NO_HEAP=1 \
	-DSKR_BLOCK_CACHE_NO_HEAP=1
LINUX_DIRECT_COMMON_SOURCES = source/linux_direct_runtime_abi.c $(LINUX_BZIMAGE) source/usir.c \
	source/block_cache.c source/x64_lift.c source/x64_run.c source/machine.c source/x64_mmu.c \
	source/x64_lapic.c source/x64_interrupt.c source/x64_syscall.c source/x64_cpuid.c
LINUX_DIRECT_LEGACY_SOURCES = source/linux_direct.c $(LINUX_DIRECT_COMMON_SOURCES)
LINUX_DIRECT_PLATFORM_SOURCES = source/linux_direct_platform.c source/linux_direct_sha256.h $(LINUX_DIRECT_COMMON_SOURCES)
LINUX_DIRECT16_ABI_SOURCES = source/linux_direct16_abi.c
LINUX_DIRECT16_LAYOUT_SOURCES = source/linux_direct16_layout.c $(LINUX_BZIMAGE) $(MACHINE)
LINUX_DIRECT16_SOURCES = source/linux_direct16_boot.c $(LINUX_DIRECT16_ABI_SOURCES) $(LINUX_DIRECT16_LAYOUT_SOURCES)
LINUX_DIRECT16_LAYOUT_TEST = $(LINUX_DIRECT16_SOURCES) $(VIRTIO_MMIO) tools/linux/replay_disk.h
# Host verification exercises the additive platform API.  The qualified
# profile-14 runtime rules below deliberately use the frozen legacy source.
LINUX_DIRECT_SOURCES = $(LINUX_DIRECT_PLATFORM_SOURCES)
HOST_TESTS = legacy usir usir-opt emitter cache pipeline native native-bare-metal translated-pe memory-transaction \
	pe64-image elf64-image linux-bzimage x64-lift translated-x64 machine x64-aot virtio-split virtio-block \
	virtio-mmio x64-mmu x64-paged x64-lapic x64-apic-bus x64-interrupt x64-pic-pit x64-pit-hlt-wake x64-uart16550 x64-virtio-machine x64-system-fault x64-system-cr3 x64-system-gdt x64-system-segments x64-system-tss x64-system-privilege x64-syscall x64-system-syscall x64-system-fs-gs x64-cpuid x64-system-cpuid x64-system-mmu-controls x64-system-stack x64-system-port-io x64-pci-config x64-native-borrowed linux-direct-report linux-direct-progress linux-direct-cache-mmu
AARCH64_TESTS = emitter native translated-pe translated-x64 x64-native-borrowed linux-bzimage machine x64-aot virtio-split \
	virtio-block virtio-mmio x64-mmu x64-paged x64-lapic x64-apic-bus x64-interrupt x64-pic-pit x64-pit-hlt-wake x64-uart16550 x64-virtio-machine x64-system-fault x64-system-cr3 x64-system-gdt x64-system-segments x64-system-tss x64-system-privilege x64-syscall x64-system-syscall x64-system-fs-gs x64-cpuid x64-system-cpuid x64-system-mmu-controls x64-system-stack x64-system-port-io x64-pci-config linux-direct-report linux-direct-progress linux-direct-cache-mmu

EXODUS_TESTS = exodus-alu-matrix exodus-cmpxchg exodus-muldiv exodus-shift-matrix \
               exodus-double-shift exodus-exchange replay-disk x64-rtc
HOST_TESTS += x64-carry $(EXODUS_TESTS) linux-direct16-abi linux-direct16-layout x64-system-apic-base linux-replay-fault-report x64-system-sse-move x64-system-sse-move-default
AARCH64_TESTS += x64-carry $(EXODUS_TESTS) linux-direct16-abi linux-direct16-layout x64-system-apic-base linux-replay-fault-report x64-system-sse-move x64-system-sse-move-default
HOST_TESTS += x64-sse-half-store x64-sse-half-store-default
AARCH64_TESTS += x64-sse-half-store x64-sse-half-store-default
HOST_TESTS += x64-sse-movups x64-sse-movups-default
AARCH64_TESTS += x64-sse-movups x64-sse-movups-default
HOST_TESTS += x64_movlhps_regression x64_movlhps_regression-default
AARCH64_TESTS += x64_movlhps_regression x64_movlhps_regression-default
HOST_TESTS += x64_rotate_byte_regression
HOST_TESTS += x64_imul_word_regression
AARCH64_TESTS += x64_rotate_byte_regression
AARCH64_TESTS += x64_imul_word_regression
HOST_TESTS += x64_g14_regression
AARCH64_TESTS += x64_g14_regression
AARCH64_TESTS += aarch64-tlb-probe
HOST_TESTS += x64-guest-memory
AARCH64_TESTS += x64-guest-memory
# Persistent translation cache (docs/perf/PERSISTENT-CACHE.md).
X64_DISK_CACHE = source/x64_disk_cache.c source/x64_disk_cache_internal.h include/skrillex/x64_disk_cache.h
X64_DISK_CACHE_FLAGS = -D_GNU_SOURCE -DSKR_X64_DISK_CACHE=1
HOST_TESTS += x64-disk-cache
AARCH64_TESTS += x64-disk-cache x64-disk-cache-fixed x64-packed-cache x64-packed-cache-slots x64-packed-cache-ring
HOST_TESTS += virtio-mmio-endpoint virtio-net replay-service replay-host-clock replay-stats virtio-gpu
AARCH64_TESTS += virtio-mmio-endpoint virtio-net replay-stats virtio-gpu
HOST_TESTS += linux-kernel-elf
AARCH64_TESTS += linux-kernel-elf
HOST_TESTS += linux-replay-code-fingerprint
AARCH64_TESTS += linux-replay-code-fingerprint
HOST_TESTS += x64-cet-disabled x64-stock-isa-gate x64-stock-isa-gate-diagnostic
AARCH64_TESTS += x64-cet-disabled x64-stock-isa-gate x64-stock-isa-gate-diagnostic
HOST_TESTS += x64-stock-cpu-init x64-stock-cpu-init-probe
AARCH64_TESTS += x64-stock-cpu-init x64-stock-cpu-init-probe
HOST_TESTS += x64-pminub x64-pminub-default
AARCH64_TESTS += x64-pminub x64-pminub-default
HOST_TESTS += x64-system-mmx-transfer x64-system-mmx-transfer-default x64-mmx-alu x64-mmx-alu-default x64-mmx-compare-pack x64-mmx-compare-pack-default
AARCH64_TESTS += x64-system-mmx-transfer x64-system-mmx-transfer-default x64-mmx-alu x64-mmx-alu-default x64-mmx-compare-pack x64-mmx-compare-pack-default
HOST_TESTS += x64-mmx-shift-multiply x64-mmx-shift-multiply-default x64-mmx-shift-multiply-sse
HOST_TESTS += x64-mmx-lock x64-mmx-lock-default
AARCH64_TESTS += x64-mmx-lock x64-mmx-lock-default
HOST_TESTS += x64-cmpxchg8b
AARCH64_TESTS += x64-mmx-shift-multiply x64-mmx-shift-multiply-default x64-mmx-shift-multiply-sse
AARCH64_TESTS += x64-cmpxchg8b
HOST_TESTS += x64-fx-controls x64-fx-controls-default
AARCH64_TESTS += x64-fx-controls x64-fx-controls-default
HOST_TESTS += x64-x87-memory x64-x87-memory-default x64-x87-memory-native-oracle
AARCH64_TESTS += x64-x87-memory x64-x87-memory-default
HOST_TESTS += x64-lea-address
AARCH64_TESTS += x64-lea-address
VIRTIO_NET = source/virtio_net.c $(VIRTIO_MMIO)
REPLAY_NET = tools/linux/replay_net.c tools/linux/replay_net.h $(VIRTIO_NET)
REPLAY_GPU = tools/linux/replay_gpu.c tools/linux/replay_gpu.h tools/virgl/egl_device.c \
	tools/virgl/egl_device.h tools/virgl/virtio_gpu_virgl.c tools/virgl/virtio_gpu_virgl.h \
	tools/linux/replay_host_output.h $(VIRTIO_GPU)
REPLAY_SOFTWARE_OUTPUT = tools/linux/replay_software_output.c tools/linux/replay_host_output.h source/linux_direct_sha256.h
REPLAY_INPUT = tools/linux/replay_input.c tools/linux/replay_input.h $(EVDEV_INPUT)
PKG_CONFIG ?= pkg-config
SLIRP_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags slirp)
SLIRP_LIBS ?= $(shell $(PKG_CONFIG) --libs slirp)
HOST_TESTS += virtio-input
AARCH64_TESTS += virtio-input
REPLAY_COMPRESSED_BLOCK = tools/linux/replay_compressed_disk.c tools/linux/replay_compressed_disk.h \
	tools/linux/replay_disk_file.h source/linux_direct_sha256.h
REPLAY_DISK = tools/linux/replay_disk.c tools/linux/replay_disk.h $(REPLAY_COMPRESSED_BLOCK) \
	$(VIRTIO_MMIO) $(X64_LEGACY_IRQ)
REPLAY_RNG_SEED = tools/linux/replay_rng_seed.c tools/linux/replay_rng_seed.h $(LINUX_BZIMAGE) $(MACHINE)
REPLAY_PLATFORM = source/x64_apic_bus.c include/skrillex/x64_apic_bus.h source/x64_ap_boot.c include/skrillex/x64_ap_boot.h tools/linux/replay_smp.h tools/linux/replay_code_fingerprint.h source/linux_direct_sha256.h tools/linux/replay_system.c tools/linux/replay_system.h tools/linux/replay_host_clock.h tools/linux/replay_stats.h tools/linux/replay_profile16.c tools/linux/replay_profile16.h tools/linux/replay_input.h tools/linux/evdev_input.h $(REPLAY_RNG_SEED) $(LINUX_DIRECT16_SOURCES) $(REPLAY_DISK) $(X64_UART) $(X64_RTC) $(X64_PCI_CONFIG)
SYSTEM_MATRIX = tests/x64_system_mmu_controls_regression.c $(X64_TEST) $(HEADERS)

.PHONY: all host check check-aarch64 check-native-bare-metal-aarch64 \
	check-x64-native-borrowed-contracts \
	check-x64-cpp-linkage \
	check-x64-native-borrowed-freestanding check-isa switch cpu-fixture switch-gpu \
	shader-compute shader-compute-input switch-gpu-spirv switch-gpu-spirv-input \
	check-shader check-superopt x64-fixtures x64-aot-fixture check-x64-cli \
	check-linux-replay check-linux-replay-aarch64 check-linux-replay-inputs \
	linux-direct16-abi linux-direct16-layout \
	linux-direct16-abi-aarch64 linux-direct16-layout-aarch64 \
	check-linux-direct16 check-linux-direct16-large \
	check-linux-direct16-aarch64 check-linux-direct16-cpp-linkage \
	linux-direct-elf4 linux-direct-elf4-aarch64 linux-direct-runtime \
	linux-direct-runtime-platform \
	linux-direct-runtime-progress linux-direct-runtime-cache-v3
all: host
host: $(BUILD_DIR)/skrillex

$(BUILD_DIR):
	mkdir -p "$@"

$(BUILD_DIR)/aarch64:
	mkdir -p "$@"

$(BUILD_DIR)/skrillex: source/main.c $(TRANSLATION) $(X64) $(LINUX_BZIMAGE) $(HEADERS) | $(BUILD_DIR)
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

$(BUILD_DIR)/native-bare-metal: tests/native_code_bare_metal_regression.c \
		source/native_code.c include/skrillex/native_code.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/translated-pe: tests/translated_pe_regression.c $(TRANSLATION) $(X64) $(LINUX_BZIMAGE) source/main.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(filter-out source/main.c,$(filter %.c,$^)) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/memory-transaction: tests/x86_memory_transaction_regression.c $(filter-out $(NATIVE),$(TRANSLATION)) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/pe64-image: tests/pe64_image_regression.c source/pe64_image.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/elf64-image: tests/elf64_image_regression.c source/elf64_image.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-bzimage: tests/linux_bzimage_regression.c $(LINUX_BZIMAGE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-replay-budget: tests/linux_replay_budget.c tools/linux/replay_budget.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-replay-fault-report: tests/linux_replay_fault_report.c tools/linux/replay_fault_report.h $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -UNDEBUG $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-replay-code-fingerprint: tests/linux_replay_code_fingerprint.c tools/linux/replay_code_fingerprint.h source/linux_direct_sha256.h $(X64_MMU) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/exodus-muldiv: tests/exodus_muldiv.c tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/exodus-shift-matrix: tests/exodus_shift_matrix.c $(SYSTEM_MATRIX) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/exodus-double-shift: tests/exodus_double_shift.c $(SYSTEM_MATRIX) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/exodus-exchange: tests/exodus_exchange.c $(SYSTEM_MATRIX) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/exodus-cmpxchg: tests/exodus_cmpxchg.c $(SYSTEM_MATRIX) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-cmpxchg8b: tests/x64_cmpxchg8b_regression.c $(SYSTEM_MATRIX) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

# Explicit native AMD64 oracle, independent of the emulator and ARM targets.
$(BUILD_DIR)/x64-cmpxchg8b-oracle: tests/x64_cmpxchg8b_oracle.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/exodus-alu-matrix: tests/exodus_alu_matrix.c $(SYSTEM_MATRIX) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/replay-disk: tests/replay_disk.c $(REPLAY_DISK) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/replay-compressed-disk: tests/replay_compressed_disk.c tests/replay_disk.c $(REPLAY_DISK) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(ZSTD_CFLAGS) $(CFLAGS) $(PEDANTIC) -DSKR_REPLAY_KERNEL_ZSTD -UNDEBUG $(filter-out tests/replay_disk.c,$(filter %.c,$^)) $(LDFLAGS) $(ZSTD_LIBS) -o "$@"

.PHONY: check-replay-compressed-disk
check-replay-compressed-disk: $(BUILD_DIR)/replay-compressed-disk $(BUILD_DIR)/ld16-reference-kernel-zstd
	$(PYTHON) -B tests/replay_compressed_disk.py --replay "$(BUILD_DIR)/ld16-reference-kernel-zstd" "$(BUILD_DIR)/replay-compressed-disk"

$(BUILD_DIR)/verify-compressed-disk: tools/linux/verify_compressed_disk.c $(REPLAY_COMPRESSED_BLOCK) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(ZSTD_CFLAGS) $(CFLAGS) $(PEDANTIC) -DSKR_REPLAY_KERNEL_ZSTD $(filter %.c,$^) $(LDFLAGS) $(ZSTD_LIBS) -o "$@"

$(BUILD_DIR)/libcompressed-independent.so: tests/replay_compressed_disk_faults.c $(REPLAY_COMPRESSED_BLOCK) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(ZSTD_CFLAGS) $(CFLAGS) $(PEDANTIC) -fPIC -shared -DSKR_REPLAY_KERNEL_ZSTD $(filter %.c,$^) -Wl,--wrap=pread64 -Wl,--wrap=pwrite64 -Wl,--wrap=fdatasync $(LDFLAGS) $(ZSTD_LIBS) -o "$@"

LD16_WINDOW_FLAGS = -DSKR_X64_SYSTEM_CANONICAL_PAIR
$(BUILD_DIR)/linux-replay: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_WINDOW_FLAGS) $(filter %.c,$^) $(LDFLAGS) -o "$@"

check-linux-replay: $(BUILD_DIR)/linux-replay $(BUILD_DIR)/linux-replay-budget
	"$(BUILD_DIR)/linux-replay-budget"
	$(PYTHON) -B tests/linux_replay_cli.py "$(BUILD_DIR)/linux-replay"

$(BUILD_DIR)/replay-stats: tests/replay_stats.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-replay-stats-clock-test: tools/linux/replay.c tests/replay_stats_clock_fixture.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_WINDOW_FLAGS) -Dclock_gettime=replay_stats_test_clock_gettime \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

.PHONY: check-replay-stats
check-replay-stats: $(BUILD_DIR)/replay-stats $(BUILD_DIR)/linux-replay $(BUILD_DIR)/linux-replay-stats-clock-test
	"$(BUILD_DIR)/replay-stats"
	$(PYTHON) -B tests/linux_replay_stats_cli.py reference "$(BUILD_DIR)/linux-replay" --clock-fixture "$(BUILD_DIR)/linux-replay-stats-clock-test"

$(BUILD_DIR)/replay-rng-seed: tests/replay_rng_seed.c $(REPLAY_RNG_SEED) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/replay-rng-seed: tests/replay_rng_seed.c $(REPLAY_RNG_SEED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/ld16-reference-rng-seed-test: tools/linux/replay.c tests/replay_rng_seed_fixture.c $(X64_TEST) $(REPLAY_PLATFORM) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -Dgetrandom=replay_rng_seed_test_getrandom $(filter %.c,$^) $(LDFLAGS) -o "$@"

.PHONY: check-replay-rng-seed
check-replay-rng-seed: $(BUILD_DIR)/replay-rng-seed $(BUILD_DIR)/ld16-reference-rng-seed-test $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/ld16-host-measure
	"$(BUILD_DIR)/replay-rng-seed"
	$(PYTHON) -B tests/linux_replay_rng_seed_cli.py "$(BUILD_DIR)/ld16-reference" "$(BUILD_DIR)/ld16-reference-rng-seed-test" "$(BUILD_DIR)/ld16-host-measure"

check-linux-replay-inputs:
	@test -d "$(LINUX_REPLAY_INPUTS_DIR)" || { \
		echo 'set LINUX_REPLAY_INPUTS_DIR to the directory containing all pinned inputs' >&2; \
		exit 2; \
	}
	cd "$(LINUX_REPLAY_INPUTS_DIR)" && \
		$(SHA256SUM) -c "$(abspath docs/linux-replay-inputs.sha256)"

$(BUILD_DIR)/linux-direct16-abi: tests/linux_direct16_abi_regression.c \
		$(LINUX_DIRECT16_ABI_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-direct16-layout: tests/linux_direct16_layout_regression.c \
		$(LINUX_DIRECT16_LAYOUT_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

# Track implemented state without advertising an incomplete x87 feature set.
# Historical experiment recipes retain their explicit frozen override separately.
LD16_DIAGNOSTIC_FLAGS = $(LD16_WINDOW_FLAGS) -DSKR_DIAGNOSTIC_TRACK_OS_XMM
LD16_NATIVE_FLAGS = -Isource -Itools/linux -D_GNU_SOURCE -include tests/x64_native_fixed_cache_config.h \
	$(LD16_DIAGNOSTIC_FLAGS) \
	-mcpu=cortex-a57 -mno-outline-atomics -ffunction-sections -fdata-sections
LD16_FIXED = tests/x64_native_fixed_cache_arena.c tests/x64_native_fixed_cache_config.h source/x64_native_fixed_cache.h

$(BUILD_DIR)/aarch64/x64-vcpu-threads: tests/x64_vcpu_threads.c $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_X64_VCPU_THREADS -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

.PHONY: check-x64-vcpu-threads
check-x64-vcpu-threads: $(BUILD_DIR)/aarch64/x64-vcpu-threads
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-vcpu-threads"
check-aarch64: check-x64-vcpu-threads

# LOCK and XCHG between two vCPU threads, built the way the console runner is.
$(BUILD_DIR)/aarch64/x64-vcpu-atomics: tests/x64_vcpu_atomics.c tests/x64_system_mmu_controls_regression.c $(X64_TEST) $(LD16_FIXED) source/x64_native_fixed_cache_dense.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 \
		-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 \
		-DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_VCPU_THREADS -UNDEBUG -static \
		$(filter-out tests/x64_system_mmu_controls_regression.c,$(filter %.c,$^)) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

.PHONY: check-x64-vcpu-atomics
check-x64-vcpu-atomics: $(BUILD_DIR)/aarch64/x64-vcpu-atomics
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-vcpu-atomics"
check-aarch64: check-x64-vcpu-atomics

# The optimising peephole is built only with guest registers kept in host
# registers, as the runtime builds it: its fixtures need that configuration.
$(BUILD_DIR)/aarch64/emitter-static: tests/aarch64_emit_regression.c $(CORE) $(EMITTER) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -DSKR_AARCH64_STATIC_REGS=1 -DSKR_AARCH64_COPYPROP=1 \
		-Wno-unused-function -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

.PHONY: check-aarch64-peephole
check-aarch64-peephole: $(BUILD_DIR)/aarch64/emitter-static
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/emitter-static"
check-aarch64: check-aarch64-peephole

# Application processor start-up (16/32-bit) and the handover to the translator.
$(BUILD_DIR)/aarch64/x64-ap-boot: tests/x64_ap_boot_regression.c source/x64_ap_boot.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

.PHONY: check-x64-ap-boot
check-x64-ap-boot: $(BUILD_DIR)/aarch64/x64-ap-boot
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/x64-ap-boot"
check-aarch64: check-x64-ap-boot

$(BUILD_DIR)/x64-disk-cache: tests/x64_disk_cache_regression.c $(X64_TEST) $(X64_DISK_CACHE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(X64_DISK_CACHE_FLAGS) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-disk-cache: tests/x64_disk_cache_regression.c $(X64_TEST) $(X64_DISK_CACHE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(X64_DISK_CACHE_FLAGS) -static -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

# The console's profile: fixed packed cache in one executable arena.
$(BUILD_DIR)/aarch64/x64-disk-cache-fixed: tests/x64_disk_cache_regression.c $(X64_TEST) $(X64_DISK_CACHE) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) $(X64_DISK_CACHE_FLAGS) \
		-DSKR_X64_FIXED_CACHE_DENSE=1 -DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_PACKED=1 \
		-static -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

# Packed fixed cache: the console geometry, then two that keep it evicting
# (few slots; a ring barely larger than one block).
X64_PACKED_TEST_FLAGS = -DSKR_X64_FIXED_CACHE_DENSE=1 -DSKR_X64_FIXED_CACHE_2WAY=1 \
	-DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 \
	-DSKR_DIAGNOSTIC_FIXED_CACHE=1
$(BUILD_DIR)/aarch64/x64-packed-cache-slots: X64_PACKED_VARIANT = -DSKR_X64_PACKED_SLOTS=64 -DSKR_X64_PACKED_RING_TEST_BYTES=131072
$(BUILD_DIR)/aarch64/x64-packed-cache-ring: X64_PACKED_VARIANT = -DSKR_X64_PACKED_RING_TEST_BYTES=66560
$(BUILD_DIR)/aarch64/x64-packed-cache $(BUILD_DIR)/aarch64/x64-packed-cache-slots $(BUILD_DIR)/aarch64/x64-packed-cache-ring: tests/x64_packed_cache_regression.c tests/x64_paged_regression.c $(X64_TEST) $(LD16_FIXED) source/x64_native_fixed_cache_dense.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) $(X64_PACKED_TEST_FLAGS) $(X64_PACKED_VARIANT) \
		-static -UNDEBUG $(filter-out tests/x64_paged_regression.c,$(filter %.c,$^)) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

$(BUILD_DIR)/aarch64/replay-stats: tests/replay_stats.c $(REPLAY_PLATFORM) $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -static -UNDEBUG \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

$(BUILD_DIR)/ld16-reference: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) $(filter %.c,$^) $(LDFLAGS) -o "$@"

# Optional native decompression; default targets have no Zstd dependency.
$(BUILD_DIR)/ld16-reference-kernel-zstd: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_KERNEL_ZSTD) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(ZSTD_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_KERNEL_ZSTD $(filter %.c,$^) $(LDFLAGS) $(ZSTD_LIBS) -o "$@"

$(BUILD_DIR)/linux-kernel-elf: tests/linux_kernel_elf_regression.c $(LINUX_KERNEL_ELF) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-kernel-elf: tests/linux_kernel_elf_regression.c $(LINUX_KERNEL_ELF) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

.PHONY: check-kernel-zstd
check-kernel-zstd: $(BUILD_DIR)/linux-kernel-elf $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/ld16-reference-kernel-zstd
	"$(BUILD_DIR)/linux-kernel-elf"
	$(PYTHON) -B tests/linux_kernel_zstd_cli.py "$(BUILD_DIR)/ld16-reference" "$(BUILD_DIR)/ld16-reference-kernel-zstd"

# Optional hosted adapter. Normal/S27 targets do not link libslirp or open sockets.
$(BUILD_DIR)/ld16-reference-net-user: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_NET) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_NET_USER $(filter %.c,$^) $(LDFLAGS) $(SLIRP_LIBS) -o "$@"

# Native graphics is opt-in. The accepted static runner keeps no EGL/VirGL dependency.
$(BUILD_DIR)/ld16-reference-gpu-virgl: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_GPU) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_GPU_VIRGL $(filter %.c,$^) $(LDFLAGS) $(VIRGL_LDLIBS) -o "$@"

# Link-time host owner is optional; this fixture exercises refusal/cleanup only.
$(BUILD_DIR)/ld16-reference-output-test: tools/linux/replay.c tests/replay_host_output_fixture.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_GPU) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_GPU_VIRGL -DSKR_REPLAY_HOST_OUTPUT $(filter %.c,$^) $(LDFLAGS) $(VIRGL_LDLIBS) -o "$@"

.PHONY: check-replay-host-output
check-replay-host-output: $(BUILD_DIR)/linux-replay $(BUILD_DIR)/ld16-reference-output-test
	$(PYTHON) -B tests/linux_replay_host_output_cli.py "$(BUILD_DIR)/linux-replay" "$(BUILD_DIR)/ld16-reference-output-test"

$(BUILD_DIR)/ld16-reference-net-gpu: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_NET) $(REPLAY_GPU) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_NET_USER -DSKR_REPLAY_GPU_VIRGL $(filter %.c,$^) $(LDFLAGS) $(SLIRP_LIBS) $(VIRGL_LDLIBS) -o "$@"

# Explicit software control with real texture capture. No default target or
# physical output selection is changed; the caller supplies a NEW directory.
$(BUILD_DIR)/ld16-reference-software-capture: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_NET) $(REPLAY_GPU) $(REPLAY_KERNEL_ZSTD) $(REPLAY_SOFTWARE_OUTPUT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(VIRGL_CPPFLAGS) $(ZSTD_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_NET_USER -DSKR_REPLAY_GPU_VIRGL -DSKR_REPLAY_KERNEL_ZSTD -DSKR_REPLAY_HOST_OUTPUT $(filter %.c,$^) $(LDFLAGS) $(SLIRP_LIBS) $(VIRGL_LDLIBS) $(ZSTD_LIBS) -o "$@"

$(BUILD_DIR)/replay-software-output: tests/replay_software_output.c tests/virtio_gpu_fixture.h $(REPLAY_SOFTWARE_OUTPUT) $(REPLAY_GPU) $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) $(VIRGL_LDLIBS) -o "$@"

.PHONY: check-software-output
check-software-output: $(BUILD_DIR)/replay-software-output $(BUILD_DIR)/ld16-reference-software-capture
	$(PYTHON) -B tests/linux_replay_software_output.py "$(BUILD_DIR)/replay-software-output" "$(BUILD_DIR)/ld16-reference-software-capture"

# Explicit native input paths only; all normal/S27 targets remain independent of libevdev.
$(BUILD_DIR)/ld16-reference-input-evdev: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_INPUT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_INPUT_EVDEV $(filter %.c,$^) $(LDFLAGS) $(LIBEVDEV_LIBS) -o "$@"

$(BUILD_DIR)/ld16-reference-net-gpu-input: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_NET) $(REPLAY_GPU) $(REPLAY_INPUT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(VIRGL_CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_NET_USER -DSKR_REPLAY_GPU_VIRGL -DSKR_REPLAY_INPUT_EVDEV $(filter %.c,$^) $(LDFLAGS) $(SLIRP_LIBS) $(VIRGL_LDLIBS) $(LIBEVDEV_LIBS) -o "$@"

$(BUILD_DIR)/replay-input: tests/replay_input.c tests/replay_input_fixture.c tests/replay_input_fixture.h $(REPLAY_INPUT) $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) \
		-Wl,--wrap=open,--wrap=poll,--wrap=libevdev_new_from_fd,--wrap=libevdev_next_event $(LIBEVDEV_LIBS) -o "$@"

$(BUILD_DIR)/aarch64/replay-input: tests/replay_input.c tests/replay_input_fixture.c tests/replay_input_fixture.h $(REPLAY_INPUT) $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) \
		-Wl,--wrap=open,--wrap=poll,--wrap=libevdev_new_from_fd,--wrap=libevdev_next_event $(LIBEVDEV_LIBS) -o "$@"

# CLI fixture replaces only native fd/event boundaries, never a production target.
$(BUILD_DIR)/ld16-reference-input-test: tools/linux/replay.c tests/replay_input_fixture.c tests/replay_input_fixture.h tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(REPLAY_INPUT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_INPUT_EVDEV $(filter %.c,$^) $(LDFLAGS) \
		-Wl,--wrap=open,--wrap=poll,--wrap=libevdev_new_from_fd,--wrap=libevdev_next_event $(LIBEVDEV_LIBS) -o "$@"

.PHONY: check-input-evdev
check-input-evdev: $(BUILD_DIR)/replay-input $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/ld16-reference-input-evdev $(BUILD_DIR)/ld16-reference-input-test
	"$(BUILD_DIR)/replay-input"
	$(PYTHON) -B tests/linux_replay_input_cli.py "$(BUILD_DIR)/ld16-reference" "$(BUILD_DIR)/ld16-reference-input-evdev" "$(BUILD_DIR)/ld16-reference-input-test"

$(BUILD_DIR)/replay-gpu: tests/replay_gpu.c $(REPLAY_GPU) $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) $(VIRGL_LDLIBS) -o "$@"

$(BUILD_DIR)/virtio-gpu-presenter: tests/virtio_gpu_presenter.c tests/virtio_gpu_fixture.h $(REPLAY_GPU) $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) $(VIRGL_LDLIBS) -o "$@"

.PHONY: check-gpu-presenter
check-gpu-presenter: $(BUILD_DIR)/virtio-gpu-presenter
	"$(BUILD_DIR)/virtio-gpu-presenter" --software-test
	"$(BUILD_DIR)/virtio-gpu-presenter" --software-test --gles

.PHONY: check-gpu-virgl
check-gpu-virgl: $(BUILD_DIR)/replay-gpu $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/ld16-reference-gpu-virgl $(BUILD_DIR)/ld16-reference-net-gpu
	"$(BUILD_DIR)/replay-gpu" --software-test
	"$(BUILD_DIR)/replay-gpu" --software-test --gles
	$(PYTHON) -B tests/linux_replay_gpu_cli.py "$(BUILD_DIR)/ld16-reference" "$(BUILD_DIR)/ld16-reference-gpu-virgl" "$(BUILD_DIR)/ld16-reference-net-gpu"

$(BUILD_DIR)/replay-net: tests/replay_net.c $(REPLAY_NET) $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) $(SLIRP_LIBS) -o "$@"

$(BUILD_DIR)/replay-net-sigpipe: tests/replay_net_sigpipe.c tests/replay_net.c $(REPLAY_NET) $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/replay_net.c,$(filter %.c,$^)) $(LDFLAGS) $(SLIRP_LIBS) \
		-Wl,--wrap=slirp_new,--wrap=slirp_input,--wrap=slirp_pollfds_poll,--wrap=slirp_cleanup -o "$@"

$(BUILD_DIR)/replay-service: tests/replay_service.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/replay-host-clock: tests/replay_host_clock.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-replay-host-clock-test: tools/linux/replay.c tests/replay_host_clock_fixture.c $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG \
		-Dclock_gettime=replay_host_clock_test_gettime -Dnanosleep=replay_host_clock_test_nanosleep \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

.PHONY: check-replay-host-clock
check-replay-host-clock: $(BUILD_DIR)/replay-host-clock $(BUILD_DIR)/linux-replay $(BUILD_DIR)/linux-replay-host-clock-test
	"$(BUILD_DIR)/replay-host-clock"
	$(PYTHON) -B tests/linux_replay_host_clock_cli.py "$(BUILD_DIR)/linux-replay" "$(BUILD_DIR)/linux-replay-host-clock-test"

.PHONY: check-net-user
check-net-user: $(BUILD_DIR)/replay-net $(BUILD_DIR)/replay-net-sigpipe $(BUILD_DIR)/replay-service $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/ld16-reference-net-user
	"$(BUILD_DIR)/replay-net"
	"$(BUILD_DIR)/replay-net-sigpipe"
	"$(BUILD_DIR)/replay-service"
	$(PYTHON) -B tests/linux_replay_net_cli.py "$(BUILD_DIR)/ld16-reference" "$(BUILD_DIR)/ld16-reference-net-user"

$(BUILD_DIR)/ld16-host-measure: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_LD16_HOST_MEASURE $(filter %.c,$^) $(LDFLAGS) -o "$@"

.PHONY: check-linux-direct16-measure
check-linux-direct16-measure: $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/ld16-host-measure
	$(PYTHON) -B tests/linux_direct16_measure.py "$(BUILD_DIR)/ld16-reference" "$(BUILD_DIR)/ld16-host-measure"

$(BUILD_DIR)/aarch64/ld16-fixed-replay: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -static \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

# Separate hosted memory owner. Existing installer and plain targets do not
# link the adapter or accept its command-line selector.
INSTALLED_RAM = 1280 1216
INSTALLED_LAYOUT = tools/linux/replay_installed1280.c tools/linux/replay_installed.h
# Exoboot v2 consumes INSTALLED1280 from an external makefile.
INSTALLED1280 = $(INSTALLED_LAYOUT) tools/linux/replay_installed1280.h
INSTALLED1216 = $(INSTALLED_LAYOUT) tools/linux/replay_installed1216.h
INSTALLED_REPLAY = $(INSTALLED_LAYOUT) tools/linux/replay.c tools/linux/replay_budget.h \
	tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(X64_TEST) $(HEADERS)
INSTALLED_TEST = tests/replay_installed1280.c $(INSTALLED_LAYOUT) $(LINUX_DIRECT16_SOURCES) \
	$(REPLAY_RNG_SEED) $(LINUX_KERNEL_ELF) $(X64_MMU) $(VIRTIO_SPLIT) \
	tools/linux/replay_profile16.c tools/linux/replay_profile16.h $(HEADERS)

$(foreach m,$(INSTALLED_RAM),$(BUILD_DIR)/installed$(m)-layout): $(BUILD_DIR)/installed%-layout: $(INSTALLED_TEST) tools/linux/replay_installed%.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -Itools/linux -DSKR_REPLAY_INSTALLED$*=1 -UNDEBUG \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

$(foreach m,$(INSTALLED_RAM),$(BUILD_DIR)/installed$(m)-reference): $(BUILD_DIR)/installed%-reference: $(INSTALLED_REPLAY) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -DSKR_REPLAY_INSTALLED$*=1 \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

$(foreach m,$(INSTALLED_RAM),$(BUILD_DIR)/installed$(m)-reference-zstd): $(BUILD_DIR)/installed%-reference-zstd: $(INSTALLED_REPLAY) $(REPLAY_KERNEL_ZSTD) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(ZSTD_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) \
		-DSKR_REPLAY_INSTALLED$*=1 -DSKR_REPLAY_KERNEL_ZSTD \
		$(filter %.c,$^) $(LDFLAGS) $(ZSTD_LIBS) -o "$@"

$(foreach m,$(INSTALLED_RAM),$(BUILD_DIR)/aarch64/installed$(m)-fixed): $(BUILD_DIR)/aarch64/installed%-fixed: $(INSTALLED_REPLAY) $(LD16_FIXED) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_REPLAY_INSTALLED$*=1 \
		-static $(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

.PHONY: $(foreach m,$(INSTALLED_RAM),check-installed$(m) check-installed$(m)-zstd check-installed$(m)-aarch64)
$(foreach m,$(INSTALLED_RAM),check-installed$(m)): check-installed%: $(BUILD_DIR)/installed%-layout $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/installed%-reference
	"$(BUILD_DIR)/installed$*-layout"
	$(PYTHON) -B tests/replay_installed1280.py reference "$(BUILD_DIR)/ld16-reference" "$(BUILD_DIR)/installed$*-reference" $(if $(filter 1216,$*),1216)

$(foreach m,$(INSTALLED_RAM),check-installed$(m)-zstd): check-installed%-zstd: $(BUILD_DIR)/ld16-reference-kernel-zstd $(BUILD_DIR)/installed%-reference-zstd
	$(PYTHON) -B tests/replay_installed1280.py zstd "$(BUILD_DIR)/ld16-reference-kernel-zstd" "$(BUILD_DIR)/installed$*-reference-zstd" $(if $(filter 1216,$*),1216)

$(foreach m,$(INSTALLED_RAM),check-installed$(m)-aarch64): check-installed%-aarch64: $(BUILD_DIR)/aarch64/ld16-fixed-replay $(BUILD_DIR)/aarch64/installed%-fixed
	$(PYTHON) -B tests/replay_installed1280.py native "$(BUILD_DIR)/aarch64/ld16-fixed-replay" \
		"$(BUILD_DIR)/aarch64/installed$*-fixed" "$(QEMU_AARCH64)" $(if $(filter 1216,$*),1216)

$(BUILD_DIR)/aarch64/ld16-fixed-replay-net-user: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(REPLAY_NET) $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_REPLAY_NET_USER \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections $(SLIRP_LIBS) -o "$@"

$(BUILD_DIR)/aarch64/ld16-fixed-replay-gpu-virgl: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(REPLAY_GPU) $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_REPLAY_GPU_VIRGL \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections $(VIRGL_LDLIBS) -o "$@"

$(BUILD_DIR)/aarch64/ld16-fixed-replay-net-gpu: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(REPLAY_NET) $(REPLAY_GPU) $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_REPLAY_NET_USER -DSKR_REPLAY_GPU_VIRGL \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections $(SLIRP_LIBS) $(VIRGL_LDLIBS) -o "$@"

$(BUILD_DIR)/aarch64/ld16-fixed-replay-input-evdev: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(REPLAY_INPUT) $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_REPLAY_INPUT_EVDEV \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections $(LIBEVDEV_LIBS) -o "$@"

$(BUILD_DIR)/aarch64/ld16-fixed-replay-net-gpu-input: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(REPLAY_PLATFORM) $(REPLAY_NET) $(REPLAY_GPU) $(REPLAY_INPUT) $(X64_TEST) $(LD16_FIXED) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(SLIRP_CFLAGS) $(VIRGL_CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_REPLAY_NET_USER -DSKR_REPLAY_GPU_VIRGL -DSKR_REPLAY_INPUT_EVDEV \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections $(SLIRP_LIBS) $(VIRGL_LDLIBS) $(LIBEVDEV_LIBS) -o "$@"

LD16_SESSION = tests/ld16_native_session.c tools/exoboot/linux_direct16_session.c source/linux_direct_sha256.h \
		tools/exoboot/linux_direct_cache_mmu.h \
		tools/exoboot/linux_direct16_session.h tools/linux/replay_system.c tools/linux/replay_system.h tools/linux/replay_stats.h \
		tools/linux/replay_clock.h tools/linux/replay_budget.h $(LINUX_DIRECT16_SOURCES) \
		source/linux_direct16_report.c $(X64_LEGACY_IRQ) $(X64_UART) $(X64_RTC) $(X64_PCI_CONFIG) \
		$(X64_NATIVE_BORROWED_TEST) source/native_code.c $(LD16_FIXED) $(HEADERS)
LD16_STORAGE = tools/exoboot/linux_direct16_storage.c tools/exoboot/linux_direct16_storage.h

$(BUILD_DIR)/ld16-storage: tests/linux_direct16_storage_regression.c $(LD16_STORAGE) \
		source/linux_direct16_abi.c source/virtio_block.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/ld16-storage-peer: $(LD16_SESSION) $(LD16_STORAGE) $(VIRTIO_MMIO) \
		tests/ld16_storage_peer.h tools/linux/replay_disk.h | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -static -UNDEBUG \
		-mgeneral-regs-only -mstrict-align -ffreestanding -fno-builtin -DSKR_LINUX_DIRECT16_STORAGE \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

$(BUILD_DIR)/aarch64/ld16-input-session: tests/ld16_input_session.c $(filter-out tests/ld16_native_session.c,$(LD16_SESSION)) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -static -UNDEBUG \
		-mgeneral-regs-only -mstrict-align -ffreestanding -fno-builtin \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections,--wrap=replay_execute -o "$@"

$(BUILD_DIR)/aarch64/ld16-session: $(LD16_SESSION) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -static -UNDEBUG \
		-mgeneral-regs-only -mstrict-align -ffreestanding -fno-builtin \
		$(filter %.c,$^) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

$(BUILD_DIR)/ld16-map: tests/linux_direct16_virt_map_regression.c tools/exoboot/linux_direct16_virt.h \
		tools/exoboot/linux_direct16_map.h tools/exoboot/linux_direct_cache_mmu.h $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/ld16-abi-map: tests/linux_direct16_abi_map_regression.c source/linux_direct16_abi.c \
		tests/linux_direct16_lease_fixture.h \
		tools/exoboot/linux_direct16_receiver.h tools/exoboot/linux_direct16_session.h \
		tools/exoboot/linux_direct16_virt.h tools/exoboot/linux_direct16_map.h \
		tools/exoboot/linux_direct_cache_mmu.h $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< source/linux_direct16_abi.c $(LDFLAGS) -o "$@"

$(BUILD_DIR)/ld16-lease-wire: tests/linux_direct16_lease_wire_regression.c source/linux_direct16_abi.c \
		tests/linux_direct16_lease_fixture.h tools/exoboot/linux_direct16_lease_wire.h \
		tools/exoboot/linux_direct16_receiver.h tools/exoboot/linux_direct16_session.h \
		tools/exoboot/linux_direct16_map.h tools/exoboot/linux_direct_cache_mmu.h $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/ld16-completion: tests/linux_direct16_completion_regression.c \
		tests/linux_direct16_lease_fixture.h tools/exoboot/linux_direct16_receiver.h \
		tools/exoboot/linux_direct16_lease_wire.h \
		source/linux_direct16_abi.c source/linux_direct16_report.c tools/exoboot/linux_direct16_completion.h \
		tools/exoboot/linux_direct16_session.h tools/exoboot/linux_direct16_map.h \
		tools/exoboot/linux_direct_cache_mmu.h $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/ld16-high-map: tests/linux_direct16_high_map_regression.c \
		tools/exoboot/linux_direct_cache_mmu.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(LDFLAGS) -o "$@"

.PHONY: check-linux-direct16-session check-linux-direct16-cpu check-linux-direct16-storage check-linux-direct16-windows
check-linux-direct16-windows: $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/aarch64/ld16-fixed-replay \
		$(BUILD_DIR)/x64-system-syscall $(BUILD_DIR)/aarch64/x64-system-syscall
	"$(BUILD_DIR)/x64-system-syscall"
	$(QEMU_AARCH64) -cpu cortex-a57 "$(BUILD_DIR)/aarch64/x64-system-syscall"
	$(PYTHON) -B tests/linux_direct16_windows.py reference "$(BUILD_DIR)/ld16-reference"
	$(PYTHON) -B tests/linux_direct16_windows.py native $(QEMU_AARCH64) -cpu cortex-a57 "$(BUILD_DIR)/aarch64/ld16-fixed-replay"

check-linux-direct16-storage: $(BUILD_DIR)/ld16-storage $(BUILD_DIR)/aarch64/ld16-storage-peer \
		$(BUILD_DIR)/ld16-reference $(BUILD_DIR)/aarch64/ld16-fixed-replay
	"$(BUILD_DIR)/ld16-storage"
	$(PYTHON) -B tests/linux_direct16_storage.py reference "$(BUILD_DIR)/ld16-reference"
	$(PYTHON) -B tests/linux_direct16_storage.py native $(QEMU_AARCH64) -cpu cortex-a57 "$(BUILD_DIR)/aarch64/ld16-fixed-replay"
ifneq ($(LD16_STORAGE_PEER),)
	$(PYTHON) -B tests/linux_direct16_storage.py --peer "$(LD16_STORAGE_PEER)" native $(QEMU_AARCH64) -cpu cortex-a57 "$(BUILD_DIR)/aarch64/ld16-storage-peer"
	$(PYTHON) -B tests/linux_direct16_storage.py --peer "$(LD16_STORAGE_PEER)" --segmented native $(QEMU_AARCH64) -cpu cortex-a57 "$(BUILD_DIR)/aarch64/ld16-storage-peer"
endif

check-linux-direct16-cpu: $(BUILD_DIR)/ld16-reference $(BUILD_DIR)/aarch64/ld16-fixed-replay
	$(PYTHON) -B tests/linux_direct16_cpu_profile.py reference "$<"
	$(PYTHON) -B tests/linux_direct16_cpu_profile.py native $(QEMU_AARCH64) -cpu cortex-a57 "$(BUILD_DIR)/aarch64/ld16-fixed-replay"

check-linux-direct16-session: $(BUILD_DIR)/aarch64/ld16-session $(BUILD_DIR)/ld16-map \
		$(BUILD_DIR)/ld16-high-map $(BUILD_DIR)/ld16-abi-map $(BUILD_DIR)/ld16-completion
	"$(BUILD_DIR)/ld16-map"
	"$(BUILD_DIR)/ld16-high-map"
	"$(BUILD_DIR)/ld16-abi-map"
	"$(BUILD_DIR)/ld16-completion"
	$(PYTHON) -B -c "import sys,pathlib;sys.path.insert(0,'tests');from linux_replay_cli import image;pathlib.Path(sys.argv[1]).write_bytes(image(bit_rmw=True))" "$(BUILD_DIR)/ld16-test-kernel"
	$(QEMU_AARCH64) -cpu cortex-a57 "$<" "$(BUILD_DIR)/ld16-test-kernel"
	$(QEMU_AARCH64) -cpu cortex-a57 "$<" "$(BUILD_DIR)/ld16-test-kernel" --high-bank

.PHONY: check-linux-direct16-build-tools check-linux-direct16-startup linux-direct16-runtime linux-direct16-receiver check-linux-direct16-receiver
check-linux-direct16-build-tools:
	$(PYTHON) -B tests/test_linux_direct16_build_tools.py

check-linux-direct16-startup: | $(BUILD_DIR)/aarch64
	sh tests/linux_direct16_startup.sh "$(BUILD_DIR)/aarch64" "$(CROSS_CC)" "$(CROSS_NM)"

linux-direct16-runtime:
	CC="$(CROSS_CC)" NM="$(CROSS_NM)" OBJCOPY="$(CROSS_OBJCOPY)" READELF="$(CROSS_READELF)" \
		sh tools/exoboot/build_linux_direct_runtime.sh "$(BUILD_DIR)/profile16-virt" profile16-virt

linux-direct16-receiver:
	CC="$(CROSS_CC)" NM="$(CROSS_NM)" sh tools/exoboot/build_linux_direct_runtime.sh "$(BUILD_DIR)/profile16-receiver" profile16-receiver

check-linux-direct16-receiver: check-linux-direct16-build-tools linux-direct16-receiver check-linux-direct16-startup \
		$(BUILD_DIR)/ld16-abi-map $(BUILD_DIR)/ld16-lease-wire
	"$(BUILD_DIR)/ld16-abi-map"
	"$(BUILD_DIR)/ld16-lease-wire"
	sh tests/linux_direct16_receiver.sh "$(BUILD_DIR)/profile16-receiver" "$(CROSS_CC)"

$(BUILD_DIR)/linux-direct16-report: tests/linux_direct16_report_regression.c source/linux_direct16_report.c $(LINUX_DIRECT16_ABI_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-direct16-boot: tests/linux_direct16_boot_regression.c $(LINUX_DIRECT16_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

linux-direct16-abi: $(BUILD_DIR)/linux-direct16-abi
	"$<"

linux-direct16-layout: $(BUILD_DIR)/linux-direct16-layout
	"$<"

check-linux-direct16: $(BUILD_DIR)/linux-direct16-abi \
		$(BUILD_DIR)/linux-direct16-layout $(BUILD_DIR)/linux-direct16-boot $(BUILD_DIR)/linux-direct16-report check-linux-direct16-cpp-linkage
	"$(BUILD_DIR)/linux-direct16-report"
	"$(BUILD_DIR)/linux-direct16-boot"
	"$(BUILD_DIR)/linux-direct16-abi"
	"$(BUILD_DIR)/linux-direct16-layout"

check-linux-direct16-large: $(BUILD_DIR)/linux-direct16-layout
	"$(BUILD_DIR)/linux-direct16-layout" --large

$(BUILD_DIR)/linux-direct-elf4: tools/linux/linux_direct_elf4_verify.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) $(filter %.c,$^) $(LDFLAGS) -o "$@"

linux-direct-elf4: $(BUILD_DIR)/linux-direct-elf4

$(BUILD_DIR)/linux-direct-elf4-progress: tools/linux/linux_direct_elf4_verify.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) \
		-DSKR_LINUX_DIRECT_PROGRESS=1 $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-direct-report: tests/linux_direct_report_regression.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-direct-progress: tests/linux_direct_progress_regression.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) \
		-DSKR_LINUX_DIRECT_PROGRESS=1 $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-direct-cache-mmu: \
	tests/linux_direct_cache_mmu_regression.c \
	tools/exoboot/linux_direct_cache_mmu.h $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) \
		-DSKR_LINUX_DIRECT_PROGRESS=1 -DSKR_LINUX_DIRECT_CACHE_MMU=1 \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-lift: tests/x64_lift_regression.c source/x64_lift.c source/usir.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/translated-x64: tests/translated_x64_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/machine: tests/machine_regression.c $(MACHINE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-aot: tests/x64_aot_regression.c $(X64_AOT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/virtio-split: tests/virtio_split_regression.c $(VIRTIO_SPLIT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/virtio-block: tests/virtio_block_regression.c $(VIRTIO_BLOCK) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/virtio-mmio: tests/virtio_mmio_regression.c $(VIRTIO_MMIO) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/virtio-mmio-endpoint: tests/virtio_mmio_endpoint_regression.c $(VIRTIO_MMIO) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/virtio-mmio-endpoint: tests/virtio_mmio_endpoint_regression.c $(VIRTIO_MMIO) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/virtio-net: tests/virtio_net_regression.c $(VIRTIO_NET) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/virtio-net: tests/virtio_net_regression.c $(VIRTIO_NET) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/virtio-gpu: tests/virtio_gpu_regression.c tests/virtio_gpu_fixture.h $(VIRTIO_GPU) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/virtio-gpu: tests/virtio_gpu_regression.c tests/virtio_gpu_fixture.h $(VIRTIO_GPU) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/virtio-gpu-virgl-smoke: tests/virtio_gpu_virgl_smoke.c tests/virtio_gpu_fixture.h \
		tests/virtio_gpu_egl_fixture.h tests/fixtures/virgl_p1_commands.h \
		tools/virgl/virtio_gpu_virgl.c tools/virgl/virtio_gpu_virgl.h $(VIRTIO_GPU) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(VIRGL_CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) \
		$(LDFLAGS) $(VIRGL_LDLIBS) -o "$@"

# Optional Linux host adapter; the portable host/check targets need no libevdev.
$(BUILD_DIR)/evdev-input: tests/evdev_input_regression.c $(EVDEV_INPUT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(LIBEVDEV_CFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) \
		-Wl,--wrap=libevdev_new_from_fd,--wrap=libevdev_next_event $(LIBEVDEV_LIBS) -o "$@"

$(BUILD_DIR)/virtio-input: tests/virtio_input_regression.c $(VIRTIO_INPUT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/virtio-input: tests/virtio_input_regression.c $(VIRTIO_INPUT) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmu: tests/x64_mmu_regression.c $(X64_MMU) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-apic-bus: tests/x64_apic_bus_regression.c source/x64_apic_bus.c $(MACHINE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-lapic: tests/x64_lapic_regression.c $(X64_LAPIC) $(MACHINE) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-interrupt: tests/x64_interrupt_regression.c $(X64_INTERRUPT) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-pic-pit: tests/x64_pic_pit_regression.c $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-rtc: tests/x64_rtc_regression.c $(X64_RTC) source/x64_pic8259.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-pit-hlt-wake: tests/x64_pit_hlt_wake_regression.c tools/linux/replay_clock.h tools/linux/replay_budget.h $(X64_TEST) $(X64_LEGACY_IRQ) $(X64_RTC) $(X64_UART) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-uart16550: tests/x64_uart16550_regression.c $(X64_UART) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-virtio-machine: tests/x64_virtio_machine_regression.c $(X64_TEST) $(VIRTIO_MMIO) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-carry: tests/x64_carry_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-carry: tests/x64_carry_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-paged: tests/x64_paged_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-fault: tests/x64_system_fault_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-cr3: tests/x64_system_cr3_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-gdt: tests/x64_system_gdt_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-segments: tests/x64_system_segments_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-tss: tests/x64_system_tss_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-privilege: tests/x64_system_privilege_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-syscall: tests/x64_syscall_regression.c $(X64_SYSCALL) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-syscall: tests/x64_system_syscall_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_WINDOW_FLAGS) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-fs-gs: tests/x64_system_fs_gs_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-cpuid: tests/x64_cpuid_regression.c $(X64_CPUID) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-cpuid: tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

# Original unchanged Ubuntu loader ISA contract: default and current diagnostic CPUID.
$(BUILD_DIR)/x64-stock-isa-gate: tests/x64_stock_isa_gate_regression.c tests/fixtures/p1_ubuntu_isa_gate.h tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_cpuid_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-stock-isa-gate-diagnostic: tests/x64_stock_isa_gate_regression.c tests/fixtures/p1_ubuntu_isa_gate.h tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(LD16_DIAGNOSTIC_FLAGS) $(filter-out tests/x64_system_cpuid_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-cet-disabled: tests/x64_cet_disabled_regression.c tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_cpuid_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-apic-base: tests/x64_system_apic_base_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-pminub: tests/x64_pminub_regression.c tests/fixtures/p1_ubuntu_pminub.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-pminub-default: tests/x64_pminub_regression.c tests/fixtures/p1_ubuntu_pminub.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

HALF_STORE_TEST = tests/x64_sse_half_store_regression.c tests/x64_system_sse_move_regression.c \
	tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS)

$(BUILD_DIR)/x64-sse-half-store: $(HALF_STORE_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-sse-half-store-default: $(HALF_STORE_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-half-store: $(HALF_STORE_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-half-store-default: $(HALF_STORE_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

MOVUPS_TEST = tests/x64_sse_movups_regression.c tests/x64_system_sse_move_regression.c \
	tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS)

$(BUILD_DIR)/x64-sse-movups: $(MOVUPS_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-sse-movups-default: $(MOVUPS_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-movups: $(MOVUPS_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-sse-movups-default: $(MOVUPS_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

ROTATE_BYTE_TEST = tests/x64_rotate_byte_regression.c tests/x64_system_sse_move_regression.c \
	tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS)

$(BUILD_DIR)/x64_rotate_byte_regression: $(ROTATE_BYTE_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64_rotate_byte_regression: $(ROTATE_BYTE_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

IMUL_WORD_TEST = tests/x64_imul_word_regression.c tests/x64_system_sse_move_regression.c \
	tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS)

$(BUILD_DIR)/x64_imul_word_regression: $(IMUL_WORD_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64_imul_word_regression: $(IMUL_WORD_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

G14_TEST = tests/x64_g14_regression.c tests/x64_g14_cases.h tests/x64_g14_vectors.h \
	tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS)

$(BUILD_DIR)/x64_g14_regression: $(G14_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64_g14_regression: $(G14_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

MOVLHPS_TEST = tests/x64_movlhps_regression.c tests/x64_system_sse_move_regression.c \
	tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS)

$(BUILD_DIR)/x64_movlhps_regression: $(MOVLHPS_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64_movlhps_regression-default: $(MOVLHPS_TEST) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64_movlhps_regression: $(MOVLHPS_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64_movlhps_regression-default: $(MOVLHPS_TEST) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-sse-move: tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-sse-move-default: tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-alu: tests/x64_mmx_alu_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-alu-default: tests/x64_mmx_alu_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-compare-pack: tests/x64_mmx_compare_pack_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-lock: tests/x64_mmx_lock_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-memory: tests/x64_mmx_memory_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-memory-default: tests/x64_mmx_memory_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-compare-pack-default: tests/x64_mmx_compare_pack_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-x87-memory: tests/x64_x87_memory_regression.c tests/x64_x87_memory_controls.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-x87-memory-default: tests/x64_x87_memory_regression.c tests/x64_x87_memory_controls.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-x87-memory-native-oracle: tests/x64_x87_memory_native_oracle.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-lock-default: tests/x64_mmx_lock_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-mmx-transfer: tests/x64_system_mmx_transfer_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-mmx-transfer-default: tests/x64_system_mmx_transfer_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-mmu-controls: tests/x64_system_mmu_controls_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-stack: tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-system-port-io: tests/x64_system_port_io_regression.c $(X64_TEST) $(X64_PCI_CONFIG) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-pci-config: tests/x64_pci_config_regression.c $(X64_PCI_CONFIG) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-native-borrowed: tests/x64_native_borrowed_regression.c \
		tests/x64_native_borrowed_config.h $(X64_NATIVE_BORROWED_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(X64_NATIVE_BORROWED_FLAGS) \
		$(filter %.c,$^) $(LDFLAGS) -Wl,--gc-sections -o "$@"
	@set -e; symbols="$$($(NM) -u "$@" | awk '{print $$NF}')"; \
		if printf '%s\n' "$$symbols" | grep -Eq \
		'^(malloc|calloc|realloc|free|skr_native_code_prepare_machine|skr_native_code_execute_prepared_machine|skr_native_code_release|skr_usir_fold_constants|skr_usir_eliminate_dead_values)$$'; then \
			echo 'heapless native runner retained an owning symbol' >&2; exit 1; \
		fi

check-x64-native-borrowed-contracts: tests/check_x64_native_borrowed_contracts.sh \
		source/x64_run.c $(HEADERS)
	sh tests/check_x64_native_borrowed_contracts.sh "$(CC)" "$(NM)"

$(BUILD_DIR)/x64-cpp-linkage-stub.o: tests/x64_cpp_linkage_stub.c $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -c $< -o "$@"

$(BUILD_DIR)/x64-cpp-linkage-x64-first.o: \
		tests/x64_cpp_linkage_x64_first.cpp $(HEADERS) | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CXXWARN) -c $< -o "$@"

$(BUILD_DIR)/x64-cpp-linkage-direct-first.o: \
		tests/x64_cpp_linkage_direct_first.cpp $(HEADERS) | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CXXWARN) -c $< -o "$@"

$(BUILD_DIR)/x64-cpp-linkage-x64-first: \
		$(BUILD_DIR)/x64-cpp-linkage-x64-first.o \
		$(BUILD_DIR)/x64-cpp-linkage-stub.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-cpp-linkage-direct-first: \
		$(BUILD_DIR)/x64-cpp-linkage-direct-first.o \
		$(BUILD_DIR)/x64-cpp-linkage-stub.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o "$@"

check-x64-cpp-linkage: \
		$(BUILD_DIR)/x64-cpp-linkage-x64-first \
		$(BUILD_DIR)/x64-cpp-linkage-direct-first
	"$(BUILD_DIR)/x64-cpp-linkage-x64-first"
	"$(BUILD_DIR)/x64-cpp-linkage-direct-first"
	@set -e; for order in x64-first direct-first; do \
		undefined="$$($(NM) -u "$(BUILD_DIR)/x64-cpp-linkage-$$order.o")"; \
		printf '%s\n' "$$undefined" | awk '{print $$NF}' | \
			grep -Fx skr_x64_run_system >/dev/null; \
		printf '%s\n' "$$undefined" | awk '{print $$NF}' | \
			grep -Fx skr_linux_direct_elf4 >/dev/null; \
		if printf '%s\n' "$$undefined" | awk '{print $$NF}' | \
			grep -Eq '^_Z.*skr_(x64_run_system|linux_direct_elf4)'; then \
			echo "C++ linkage leaked for $$order include order" >&2; exit 1; \
		fi; \
	done

$(BUILD_DIR)/linux-direct16-c-linkage.o: source/linux_direct16_abi.c \
		$(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -c $< -o "$@"

$(BUILD_DIR)/linux-direct16-cpp-linkage-direct-first.o: \
		tests/linux_direct16_cpp_linkage_direct_first.cpp \
		$(HEADERS) | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CXXWARN) -c $< -o "$@"

$(BUILD_DIR)/linux-direct16-cpp-linkage-machine-first.o: \
		tests/linux_direct16_cpp_linkage_machine_first.cpp \
		$(HEADERS) | $(BUILD_DIR)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CXXWARN) -c $< -o "$@"

$(BUILD_DIR)/linux-direct16-cpp-linkage-direct-first: \
		$(BUILD_DIR)/linux-direct16-cpp-linkage-direct-first.o \
		$(BUILD_DIR)/linux-direct16-c-linkage.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o "$@"

$(BUILD_DIR)/linux-direct16-cpp-linkage-machine-first: \
		$(BUILD_DIR)/linux-direct16-cpp-linkage-machine-first.o \
		$(BUILD_DIR)/linux-direct16-c-linkage.o
	$(CXX) $(CXXFLAGS) $^ $(LDFLAGS) -o "$@"

check-linux-direct16-cpp-linkage: \
		$(BUILD_DIR)/linux-direct16-cpp-linkage-direct-first \
		$(BUILD_DIR)/linux-direct16-cpp-linkage-machine-first
	"$(BUILD_DIR)/linux-direct16-cpp-linkage-direct-first"
	"$(BUILD_DIR)/linux-direct16-cpp-linkage-machine-first"
	@set -e; for order in direct-first machine-first; do \
		undefined="$$($(NM) -u "$(BUILD_DIR)/linux-direct16-cpp-linkage-$$order.o")"; \
		printf '%s\n' "$$undefined" | awk '{print $$NF}' | \
			grep -Fx skr_linux_direct16_encode_inputs >/dev/null; \
		printf '%s\n' "$$undefined" | awk '{print $$NF}' | \
			grep -Fx skr_linux_direct16_report_valid >/dev/null; \
		if printf '%s\n' "$$undefined" | awk '{print $$NF}' | \
			grep -Eq '^_Z.*skr_linux_direct16_'; then \
			echo "C++ profile16 linkage leaked for $$order include order" >&2; exit 1; \
		fi; \
	done

$(BUILD_DIR)/aarch64/emitter: tests/aarch64_emit_regression.c $(CORE) $(EMITTER) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/native: tests/native_code_regression.c $(CORE) $(EMITTER) $(NATIVE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/native-bare-metal.o: source/native_code.c \
		include/skrillex/native_code.h | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -ffreestanding \
		-fno-builtin -mgeneral-regs-only \
		-DSKR_NATIVE_CODE_BARE_METAL=1 \
		-DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000 \
		-DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000 \
		-c $< -o "$@"

check-native-bare-metal-aarch64: $(BUILD_DIR)/aarch64/native-bare-metal.o
	@set -e; undefined="$$($(CROSS_NM) -u $< | awk '{print $$2}')"; \
		test "$$undefined" = memcpy
	$(CROSS_OBJDUMP) -d $< > "$(BUILD_DIR)/aarch64/native-bare-metal.dis"
	grep -Eq '[[:space:]]mrs[[:space:]].*ctr_el0' "$(BUILD_DIR)/aarch64/native-bare-metal.dis"
	grep -Eq '[[:space:]]dc[[:space:]]+cvau' "$(BUILD_DIR)/aarch64/native-bare-metal.dis"
	grep -Eq '[[:space:]]ic[[:space:]]+ivau' "$(BUILD_DIR)/aarch64/native-bare-metal.dis"
	grep -Eq '[[:space:]]dsb[[:space:]]+sy' "$(BUILD_DIR)/aarch64/native-bare-metal.dis"
	grep -Eq '[[:space:]]isb([[:space:]]|$$)' "$(BUILD_DIR)/aarch64/native-bare-metal.dis"

$(BUILD_DIR)/aarch64/translated-pe: tests/translated_pe_regression.c $(TRANSLATION) $(X64) $(LINUX_BZIMAGE) source/main.c $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -static $(filter-out source/main.c,$(filter %.c,$^)) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/aarch64/translated-x64: tests/translated_x64_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-native-borrowed-run.o: source/x64_run.c \
		tests/x64_native_borrowed_config.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(X64_NATIVE_BORROWED_FLAGS) \
		-c $< -o "$@"
	@set -e; symbols="$$($(CROSS_NM) -u "$@" | awk '{print $$NF}')"; \
		if printf '%s\n' "$$symbols" | grep -Eq \
		'^(malloc|calloc|realloc|free|skr_native_code_prepare_machine|skr_native_code_execute_prepared_machine|skr_native_code_release|skr_usir_fold_constants|skr_usir_eliminate_dead_values)$$'; then \
			echo 'AArch64 runner object retained an owning symbol' >&2; exit 1; \
		fi; \
		printf '%s\n' "$$symbols" | grep -Fx skr_native_code_execute_machine >/dev/null

$(BUILD_DIR)/aarch64/x64-native-borrowed-freestanding.o: \
		$(X64_NATIVE_BORROWED_TEST) $(NATIVE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) \
		$(X64_NATIVE_BORROWED_FREESTANDING_FLAGS) -nostdlib -no-pie -Wl,-r \
		$(filter %.c,$^) -o "$@"

check-x64-native-borrowed-freestanding: \
		$(BUILD_DIR)/aarch64/x64-native-borrowed-freestanding.o
	@set -e; symbols="$$($(CROSS_NM) -a "$<" | awk '{print $$NF}')"; \
		if printf '%s\n' "$$symbols" | grep -Eq \
		'^(malloc|calloc|realloc|free|skr_usir_fold_constants|skr_usir_eliminate_dead_values)$$'; then \
			echo 'freestanding aggregate retained an allocator/optimizer symbol' >&2; exit 1; \
		fi; \
		undefined="$$($(CROSS_NM) -u "$<" | awk '{print $$NF}' | sort | tr '\n' ' ')"; \
		test "$$undefined" = 'memcmp memcpy memmove memset '

$(BUILD_DIR)/aarch64/x64-native-borrowed: tests/x64_native_borrowed_regression.c \
		tests/x64_native_borrowed_config.h $(X64_NATIVE_BORROWED_TEST) $(NATIVE) \
		$(HEADERS) $(BUILD_DIR)/aarch64/x64-native-borrowed-run.o | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(X64_NATIVE_BORROWED_FLAGS) \
		-static $(filter %.c,$^) $(LDFLAGS) -Wl,--gc-sections -o "$@"
	@set -e; symbols="$$($(CROSS_NM) -a "$@" | awk '{print $$NF}')"; \
		if printf '%s\n' "$$symbols" | grep -Eq \
		'^(skr_native_code_prepare_machine|skr_native_code_execute_prepared_machine|skr_native_code_release|skr_usir_fold_constants|skr_usir_eliminate_dead_values)$$'; then \
			echo 'AArch64 heapless native runner retained a prepared/optimizer symbol' >&2; exit 1; \
		fi

$(BUILD_DIR)/aarch64/linux-bzimage: tests/linux_bzimage_regression.c $(LINUX_BZIMAGE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-replay-budget: tests/linux_replay_budget.c tools/linux/replay_budget.h | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-replay-fault-report: tests/linux_replay_fault_report.c tools/linux/replay_fault_report.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -UNDEBUG -static $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-replay-code-fingerprint: tests/linux_replay_code_fingerprint.c tools/linux/replay_code_fingerprint.h source/linux_direct_sha256.h $(X64_MMU) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_DIAGNOSTIC_FLAGS) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/exodus-muldiv: tests/exodus_muldiv.c tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/exodus-shift-matrix: tests/exodus_shift_matrix.c $(SYSTEM_MATRIX) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/exodus-double-shift: tests/exodus_double_shift.c $(SYSTEM_MATRIX) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/exodus-exchange: tests/exodus_exchange.c $(SYSTEM_MATRIX) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/exodus-cmpxchg: tests/exodus_cmpxchg.c $(SYSTEM_MATRIX) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-cmpxchg8b: tests/x64_cmpxchg8b_regression.c $(SYSTEM_MATRIX) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/exodus-alu-matrix: tests/exodus_alu_matrix.c $(SYSTEM_MATRIX) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $< $(X64_TEST) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/replay-disk: tests/replay_disk.c $(REPLAY_DISK) $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-replay: tools/linux/replay.c tools/linux/replay_budget.h tools/linux/replay_clock.h tools/linux/replay_fault_report.h $(X64_TEST) $(REPLAY_PLATFORM) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_WINDOW_FLAGS) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

check-linux-replay-aarch64: $(BUILD_DIR)/aarch64/linux-replay $(BUILD_DIR)/aarch64/linux-replay-budget
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/linux-replay-budget"
	$(PYTHON) -B tests/linux_replay_cli.py "$(QEMU_AARCH64)" "$(BUILD_DIR)/aarch64/linux-replay"

$(BUILD_DIR)/aarch64/linux-direct16-abi: \
		tests/linux_direct16_abi_regression.c \
		$(LINUX_DIRECT16_ABI_SOURCES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-direct16-layout: \
		tests/linux_direct16_layout_regression.c \
		$(LINUX_DIRECT16_LAYOUT_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

linux-direct16-abi-aarch64: $(BUILD_DIR)/aarch64/linux-direct16-abi
	$(QEMU_AARCH64) "$<"

linux-direct16-layout-aarch64: $(BUILD_DIR)/aarch64/linux-direct16-layout
	$(QEMU_AARCH64) "$<"

check-linux-direct16-aarch64: $(BUILD_DIR)/aarch64/linux-direct16-abi \
		$(BUILD_DIR)/aarch64/linux-direct16-layout
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/linux-direct16-abi"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/linux-direct16-layout"

$(BUILD_DIR)/aarch64/linux-direct-elf4: tools/linux/linux_direct_elf4_verify.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) \
		-DSKR_LINUX_DIRECT_STACK_AUDIT=1 -static -pthread $(filter %.c,$^) \
		$(LDFLAGS) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc -o "$@"

linux-direct-elf4-aarch64: $(BUILD_DIR)/aarch64/linux-direct-elf4

$(BUILD_DIR)/aarch64/linux-direct-elf4-progress: tools/linux/linux_direct_elf4_verify.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) \
		-DSKR_LINUX_DIRECT_PROGRESS=1 -DSKR_LINUX_DIRECT_STACK_AUDIT=1 \
		-static -pthread $(filter %.c,$^) $(LDFLAGS) \
		-Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc -o "$@"

$(BUILD_DIR)/linux-direct-runtime/linux-direct-elf4.bin: \
	tools/exoboot/linux_direct_runtime.S \
	tools/exoboot/linux_direct_runtime.c \
	tools/exoboot/linux_direct_runtime.ld \
	tools/exoboot/build_linux_direct_runtime.sh \
	$(LINUX_DIRECT_LEGACY_SOURCES) $(HEADERS)
	sh tools/exoboot/build_linux_direct_runtime.sh "$(BUILD_DIR)/linux-direct-runtime"

linux-direct-runtime: $(BUILD_DIR)/linux-direct-runtime/linux-direct-elf4.bin

$(BUILD_DIR)/linux-direct-runtime-platform/linux-direct-platform14-v1.bin: \
	tools/exoboot/linux_direct_runtime.S \
	tools/exoboot/linux_direct_runtime.c \
	tools/exoboot/linux_direct_runtime.ld \
	tools/exoboot/build_linux_direct_runtime.sh \
	$(LINUX_DIRECT_PLATFORM_SOURCES) $(HEADERS)
	sh tools/exoboot/build_linux_direct_runtime.sh \
		"$(BUILD_DIR)/linux-direct-runtime-platform" platform

linux-direct-runtime-platform: \
	$(BUILD_DIR)/linux-direct-runtime-platform/linux-direct-platform14-v1.bin

$(BUILD_DIR)/linux-direct-runtime-progress/linux-direct-elf4-progress.bin: \
	tools/exoboot/linux_direct_runtime.S \
	tools/exoboot/linux_direct_runtime.c \
	tools/exoboot/linux_direct_runtime.ld \
	tools/exoboot/build_linux_direct_runtime.sh \
	$(LINUX_DIRECT_LEGACY_SOURCES) $(HEADERS)
	sh tools/exoboot/build_linux_direct_runtime.sh \
		"$(BUILD_DIR)/linux-direct-runtime-progress" progress

linux-direct-runtime-progress: \
	$(BUILD_DIR)/linux-direct-runtime-progress/linux-direct-elf4-progress.bin

$(BUILD_DIR)/linux-direct-runtime-cache-v3/linux-direct-elf4-cache-v3.bin: \
	tools/exoboot/linux_direct_runtime.S \
	tools/exoboot/linux_direct_runtime.c \
	tools/exoboot/linux_direct_cache_mmu.c \
	tools/exoboot/linux_direct_cache_mmu.h \
	tools/exoboot/linux_direct_runtime.ld \
	tools/exoboot/build_linux_direct_runtime.sh \
	$(LINUX_DIRECT_LEGACY_SOURCES) $(HEADERS)
	sh tools/exoboot/build_linux_direct_runtime.sh \
		"$(BUILD_DIR)/linux-direct-runtime-cache-v3" cache-mmu

linux-direct-runtime-cache-v3: \
	$(BUILD_DIR)/linux-direct-runtime-cache-v3/linux-direct-elf4-cache-v3.bin

$(BUILD_DIR)/aarch64/linux-direct-report: tests/linux_direct_report_regression.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-direct-progress: tests/linux_direct_progress_regression.c $(LINUX_DIRECT_SOURCES) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LINUX_DIRECT_DEFINES) \
		-DSKR_LINUX_DIRECT_PROGRESS=1 -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/linux-direct-cache-mmu: \
	tests/linux_direct_cache_mmu_regression.c \
	tools/exoboot/linux_direct_cache_mmu.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static \
		-DSKR_LINUX_DIRECT_PROGRESS=1 -DSKR_LINUX_DIRECT_CACHE_MMU=1 \
		$(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/machine: tests/machine_regression.c $(MACHINE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-aot: tests/x64_aot_regression.c $(X64_AOT) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/virtio-split: tests/virtio_split_regression.c $(VIRTIO_SPLIT) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/virtio-block: tests/virtio_block_regression.c $(VIRTIO_BLOCK) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/virtio-mmio: tests/virtio_mmio_regression.c $(VIRTIO_MMIO) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmu: tests/x64_mmu_regression.c $(X64_MMU) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-apic-bus: tests/x64_apic_bus_regression.c source/x64_apic_bus.c $(MACHINE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-lapic: tests/x64_lapic_regression.c $(X64_LAPIC) $(MACHINE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-interrupt: tests/x64_interrupt_regression.c $(X64_INTERRUPT) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-pic-pit: tests/x64_pic_pit_regression.c $(X64_LEGACY_IRQ) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-rtc: tests/x64_rtc_regression.c $(X64_RTC) source/x64_pic8259.c $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-pit-hlt-wake: tests/x64_pit_hlt_wake_regression.c tools/linux/replay_clock.h tools/linux/replay_budget.h $(X64_TEST) $(X64_LEGACY_IRQ) $(X64_RTC) $(X64_UART) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-uart16550: tests/x64_uart16550_regression.c $(X64_UART) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-virtio-machine: tests/x64_virtio_machine_regression.c $(X64_TEST) $(VIRTIO_MMIO) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-paged: tests/x64_paged_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-fault: tests/x64_system_fault_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-cr3: tests/x64_system_cr3_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-gdt: tests/x64_system_gdt_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-segments: tests/x64_system_segments_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-tss: tests/x64_system_tss_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-privilege: tests/x64_system_privilege_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-syscall: tests/x64_syscall_regression.c $(X64_SYSCALL) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-syscall: tests/x64_system_syscall_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_WINDOW_FLAGS) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-fs-gs: tests/x64_system_fs_gs_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-cpuid: tests/x64_cpuid_regression.c $(X64_CPUID) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-cpuid: tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-stock-isa-gate: tests/x64_stock_isa_gate_regression.c tests/fixtures/p1_ubuntu_isa_gate.h tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_cpuid_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-stock-isa-gate-diagnostic: tests/x64_stock_isa_gate_regression.c tests/fixtures/p1_ubuntu_isa_gate.h tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(LD16_DIAGNOSTIC_FLAGS) -static $(filter-out tests/x64_system_cpuid_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-cet-disabled: tests/x64_cet_disabled_regression.c tests/x64_system_cpuid_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_cpuid_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-apic-base: tests/x64_system_apic_base_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-pminub: tests/x64_pminub_regression.c tests/fixtures/p1_ubuntu_pminub.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-pminub-default: tests/x64_pminub_regression.c tests/fixtures/p1_ubuntu_pminub.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-sse-move: tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-sse-move-default: tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-alu: tests/x64_mmx_alu_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-alu-default: tests/x64_mmx_alu_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-compare-pack: tests/x64_mmx_compare_pack_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-lock: tests/x64_mmx_lock_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-memory: tests/x64_mmx_memory_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-memory-default: tests/x64_mmx_memory_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-compare-pack-default: tests/x64_mmx_compare_pack_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-x87-memory: tests/x64_x87_memory_regression.c tests/x64_x87_memory_controls.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-x87-memory-default: tests/x64_x87_memory_regression.c tests/x64_x87_memory_controls.h tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-lock-default: tests/x64_mmx_lock_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-mmx-transfer: tests/x64_system_mmx_transfer_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-mmx-transfer-default: tests/x64_system_mmx_transfer_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-mmu-controls: tests/x64_system_mmu_controls_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-stack: tests/x64_system_stack_regression.c $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-system-port-io: tests/x64_system_port_io_regression.c $(X64_TEST) $(X64_PCI_CONFIG) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-pci-config: tests/x64_pci_config_regression.c $(X64_PCI_CONFIG) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/skrillex: source/main.c $(TRANSLATION) $(X64) $(LINUX_BZIMAGE) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -DSKR_ENABLE_TRANSLATION -static $(filter %.c,$^) $(LDFLAGS) -lm -o "$@"

$(BUILD_DIR)/SkrillexCPU-test.exe: $(BUILD_DIR)/translated-pe
	"$<" --write-pe "$@"

$(BUILD_DIR)/Skrillex-memory-test.exe: $(BUILD_DIR)/translated-pe
	"$<" --write-memory-pe "$@"

$(BUILD_DIR)/Skrillex-memory-fault-test.exe: $(BUILD_DIR)/translated-pe
	"$<" --write-memory-fault-pe "$@"

cpu-fixture: $(BUILD_DIR)/SkrillexCPU-test.exe $(BUILD_DIR)/Skrillex-memory-test.exe \
	$(BUILD_DIR)/Skrillex-memory-fault-test.exe

$(BUILD_DIR)/SkrillexX64-test.exe: $(BUILD_DIR)/translated-x64
	"$<" --write-pe "$@"

$(BUILD_DIR)/SkrillexX64-test.elf: $(BUILD_DIR)/translated-x64
	"$<" --write-elf "$@"

$(BUILD_DIR)/SkrillexX64-memory-test.exe: $(BUILD_DIR)/translated-x64
	"$<" --write-memory-pe "$@"

$(BUILD_DIR)/SkrillexX64-segments-test.elf: $(BUILD_DIR)/translated-x64
	"$<" --write-segmented-elf "$@"

$(BUILD_DIR)/SkrillexX64-segments-fault.elf: $(BUILD_DIR)/translated-x64
	"$<" --write-segmented-fault-elf "$@"

$(BUILD_DIR)/SkrillexX64-sections-test.exe: $(BUILD_DIR)/translated-x64
	"$<" --write-sectioned-pe "$@"

x64-fixtures: $(BUILD_DIR)/SkrillexX64-test.exe $(BUILD_DIR)/SkrillexX64-test.elf \
	$(BUILD_DIR)/SkrillexX64-memory-test.exe $(BUILD_DIR)/SkrillexX64-segments-test.elf \
	$(BUILD_DIR)/SkrillexX64-segments-fault.elf $(BUILD_DIR)/SkrillexX64-sections-test.exe

$(BUILD_DIR)/SkrillexX64-entry.skraot: $(BUILD_DIR)/SkrillexX64-test.exe $(BUILD_DIR)/skrillex
	rm -f -- "$@"
	"$(BUILD_DIR)/skrillex" --prepare-x64 "$<" "$@"

x64-aot-fixture: $(BUILD_DIR)/SkrillexX64-entry.skraot

check-x64-cli: host x64-fixtures x64-aot-fixture
	@set -e; for ext in exe elf; do \
		"$(BUILD_DIR)/skrillex" --x64 "$(BUILD_DIR)/SkrillexX64-test.$$ext" \
			> "$(BUILD_DIR)/x64-$$ext.log"; \
		grep -Fx 'AMD64 return RAX=0100000000000005' "$(BUILD_DIR)/x64-$$ext.log"; \
	done
	"$(BUILD_DIR)/skrillex" --x64 "$(BUILD_DIR)/SkrillexX64-memory-test.exe" > "$(BUILD_DIR)/x64-memory.log"
	grep -Fx 'AMD64 return RAX=e1786a5240312abc' "$(BUILD_DIR)/x64-memory.log"
	"$(BUILD_DIR)/skrillex" --x64 "$(BUILD_DIR)/SkrillexX64-segments-test.elf" > "$(BUILD_DIR)/x64-segments.log"
	grep -Fx 'AMD64 return RAX=8877665544332211' "$(BUILD_DIR)/x64-segments.log"
	"$(BUILD_DIR)/skrillex" --x64 "$(BUILD_DIR)/SkrillexX64-sections-test.exe" > "$(BUILD_DIR)/x64-sections.log"
	grep -Fx 'AMD64 return RAX=1020304050607080' "$(BUILD_DIR)/x64-sections.log"
	@status=0; "$(BUILD_DIR)/skrillex" --x64 "$(BUILD_DIR)/SkrillexX64-segments-fault.elf" \
		> "$(BUILD_DIR)/x64-segments-fault.log" || status=$$?; test "$$status" = 3
	grep -Fx 'AMD64 memory stop at 0000000140002000 width=8 (physical access denied)' \
		"$(BUILD_DIR)/x64-segments-fault.log"
	"$(BUILD_DIR)/skrillex" --verify-x64-aot "$(BUILD_DIR)/SkrillexX64-test.elf" \
		"$(BUILD_DIR)/SkrillexX64-entry.skraot"

HOST_TESTS += exoboot-machine-draft
AARCH64_TESTS += exoboot-machine-draft

$(BUILD_DIR)/exoboot-machine-draft: tests/exoboot_machine_draft_regression.c include/skrillex/exoboot_machine_draft.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $< $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/exoboot-machine-draft: tests/exoboot_machine_draft_regression.c include/skrillex/exoboot_machine_draft.h | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $< $(LDFLAGS) -o "$@"

check: host $(addprefix $(BUILD_DIR)/,$(HOST_TESTS)) \
	check-x64-native-borrowed-contracts check-x64-cpp-linkage \
	check-linux-direct16-cpp-linkage check-linux-direct16-build-tools check-x64-cli check-linux-replay
	"$(BUILD_DIR)/skrillex"
	@set -e; for test in $(HOST_TESTS); do "$(BUILD_DIR)/$$test"; done

check-aarch64: $(addprefix $(BUILD_DIR)/aarch64/,$(AARCH64_TESTS)) \
	check-native-bare-metal-aarch64 check-x64-native-borrowed-freestanding \
	$(BUILD_DIR)/aarch64/skrillex \
	cpu-fixture x64-fixtures x64-aot-fixture check-linux-replay-aarch64
	@set -e; for test in $(AARCH64_TESTS); do $(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/$$test"; done
	@status=0; $(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate \
		"$(BUILD_DIR)/SkrillexCPU-test.exe" > "$(BUILD_DIR)/aarch64/translated-pe.log" || status=$$?; \
		cat "$(BUILD_DIR)/aarch64/translated-pe.log"; test "$$status" = 6
	grep -Fx 'Native blocks: 4; cache hits: 1; invalidated blocks: 1' "$(BUILD_DIR)/aarch64/translated-pe.log"
	grep -Fx 'Executed guest instructions: 22' "$(BUILD_DIR)/aarch64/translated-pe.log"
	@status=0; $(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate \
		"$(BUILD_DIR)/Skrillex-memory-test.exe" > "$(BUILD_DIR)/aarch64/translated-memory.log" || status=$$?; \
		cat "$(BUILD_DIR)/aarch64/translated-memory.log"; test "$$status" = 6
	grep -Fx 'Native blocks: 5; cache hits: 1; invalidated blocks: 1' "$(BUILD_DIR)/aarch64/translated-memory.log"
	grep -Fx 'Native memory blocks: 1; memory fallbacks: 0' "$(BUILD_DIR)/aarch64/translated-memory.log"
	grep -Fx 'Executed guest instructions: 22' "$(BUILD_DIR)/aarch64/translated-memory.log"
	@status=0; $(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate \
		"$(BUILD_DIR)/Skrillex-memory-fault-test.exe" > "$(BUILD_DIR)/aarch64/translated-fault.log" || status=$$?; \
		cat "$(BUILD_DIR)/aarch64/translated-fault.log"; test "$$status" = 3
	grep -Fx 'Last memory fallback: guest address=00401ffe width=4' "$(BUILD_DIR)/aarch64/translated-fault.log"
	grep -E '^Registers EAX=12345678 .* EIP=0040101f$$' "$(BUILD_DIR)/aarch64/translated-fault.log"
	@set -e; for ext in exe elf; do \
		$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate-x64 \
			"$(BUILD_DIR)/SkrillexX64-test.$$ext" > "$(BUILD_DIR)/aarch64/x64-$$ext.log"; \
		grep -Fx 'AMD64 instructions: 5; native blocks: 2; cache hits: 0' \
			"$(BUILD_DIR)/aarch64/x64-$$ext.log"; \
		grep -Fx 'AMD64 return RAX=0100000000000005' "$(BUILD_DIR)/aarch64/x64-$$ext.log"; \
	done
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate-x64 \
		"$(BUILD_DIR)/SkrillexX64-memory-test.exe" > "$(BUILD_DIR)/aarch64/x64-memory.log"
	grep -Fx 'AMD64 instructions: 5; native blocks: 4; cache hits: 0' "$(BUILD_DIR)/aarch64/x64-memory.log"
	grep -Fx 'AMD64 return RAX=e1786a5240312abc' "$(BUILD_DIR)/aarch64/x64-memory.log"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate-x64 \
		"$(BUILD_DIR)/SkrillexX64-segments-test.elf" > "$(BUILD_DIR)/aarch64/x64-segments.log"
	grep -Fx 'AMD64 instructions: 5; native blocks: 5; cache hits: 0' "$(BUILD_DIR)/aarch64/x64-segments.log"
	grep -Fx 'AMD64 return RAX=8877665544332211' "$(BUILD_DIR)/aarch64/x64-segments.log"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate-x64 \
		"$(BUILD_DIR)/SkrillexX64-sections-test.exe" > "$(BUILD_DIR)/aarch64/x64-sections.log"
	grep -Fx 'AMD64 instructions: 5; native blocks: 5; cache hits: 0' "$(BUILD_DIR)/aarch64/x64-sections.log"
	grep -Fx 'AMD64 return RAX=1020304050607080' "$(BUILD_DIR)/aarch64/x64-sections.log"
	@status=0; $(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --translate-x64 \
		"$(BUILD_DIR)/SkrillexX64-segments-fault.elf" > "$(BUILD_DIR)/aarch64/x64-segments-fault.log" \
		|| status=$$?; test "$$status" = 3
	grep -F 'AMD64 stopped at 000000014000100e opcode=48: guest memory fault' \
		"$(BUILD_DIR)/aarch64/x64-segments-fault.log"
	$(QEMU_AARCH64) "$(BUILD_DIR)/aarch64/skrillex" --verify-x64-aot \
		"$(BUILD_DIR)/SkrillexX64-test.elf" "$(BUILD_DIR)/SkrillexX64-entry.skraot" \
		> "$(BUILD_DIR)/aarch64/x64-aot.log"
	grep -E '^AMD64 AOT verified entry=0000000140001000 size=[1-9][0-9]*$$' "$(BUILD_DIR)/aarch64/x64-aot.log"

check-isa:
	$(PYTHON) -B -m unittest discover -s tests/isa -p 'test_*.py'

check-shader:
	$(PYTHON) -B -m unittest discover -s tests/shader -p 'test_*.py'

check-superopt:
	$(PYTHON) -B -m unittest discover -s tests/superopt -p 'test_*.py'

$(BUILD_DIR)/shader:
	mkdir -p "$@"

$(BUILD_DIR)/shader/storage-arithmetic.spv: tests/shader/fixtures/storage_arithmetic.spvasm | $(BUILD_DIR)/shader
	$(SPIRV_AS) --target-env spv1.5 "$<" -o "$@"

$(BUILD_DIR)/shader/storage-arithmetic.glsl: $(BUILD_DIR)/shader/storage-arithmetic.spv tools/shader/spirv_compute.py tools/isa/spirv_decode.py
	$(PYTHON) -B tools/shader/spirv_compute.py "$<" --spirv-val "$(SPIRV_VAL)" --glsl "$@"

$(BUILD_DIR)/shader/storage-input-arithmetic.spv: tests/shader/fixtures/storage_input_arithmetic.spvasm | $(BUILD_DIR)/shader
	$(SPIRV_AS) --target-env spv1.5 "$<" -o "$@"

$(BUILD_DIR)/shader/storage-input-arithmetic.glsl: $(BUILD_DIR)/shader/storage-input-arithmetic.spv tools/shader/spirv_compute.py tools/isa/spirv_decode.py
	$(PYTHON) -B tools/shader/spirv_compute.py "$<" --spirv-val "$(SPIRV_VAL)" --glsl "$@"

shader-compute: $(SPIRV_COMPUTE_GLSL)

shader-compute-input: $(SPIRV_INPUT_GLSL)

switch: $(BUILD_DIR)/Skrillex-Universal.nro

switch-gpu:
	$(MAKE) -C experiments/switch_gpu DEVKITPRO="$(DEVKITPRO)" SPIRV_COMPUTE_GLSL= SPIRV_INPUT_GLSL=

switch-gpu-spirv: shader-compute
	$(MAKE) -C experiments/switch_gpu DEVKITPRO="$(DEVKITPRO)" \
		SPIRV_COMPUTE_GLSL="$(abspath $(SPIRV_COMPUTE_GLSL))" SPIRV_INPUT_GLSL=

switch-gpu-spirv-input: shader-compute-input
	$(MAKE) -C experiments/switch_gpu DEVKITPRO="$(DEVKITPRO)" \
		SPIRV_COMPUTE_GLSL= SPIRV_INPUT_GLSL="$(abspath $(SPIRV_INPUT_GLSL))"

$(BUILD_DIR)/Skrillex-Universal.elf: source/main.c $(TRANSLATION) $(X64) $(HEADERS) Makefile \
		$(SWITCH_LIBNX)/switch.specs | $(BUILD_DIR)
	"$(SWITCH_CC)" $(CPPFLAGS) $(CFLAGS) $(WARN) $(SWITCH_FLAGS) $(filter %.c,$^) \
		-I"$(SWITCH_LIBNX)/include" -specs="$(SWITCH_LIBNX)/switch.specs" \
		-Wl,--gc-sections -lm "$(SWITCH_LIBNX)/lib/libnx.a" -o "$@"

$(BUILD_DIR)/Skrillex-Universal.nacp: Makefile | $(BUILD_DIR)
	"$(DEVKITPRO)/tools/bin/nacptool" --create "Skrillex Universal" InfraCare 0.76.0 "$@"

$(BUILD_DIR)/Skrillex-Universal.nro: $(BUILD_DIR)/Skrillex-Universal.elf $(BUILD_DIR)/Skrillex-Universal.nacp
	"$(DEVKITPRO)/tools/bin/elf2nro" "$<" "$@" --nacp="$(word 2,$^)"

# Optional partial link only: no firmware entry, libc, or platform memory
# implementations. Use a separate BUILD_DIR per toolchain/architecture.
PREOS_CC ?= $(CC)
PREOS_ARCH_FLAGS ?=
PREOS_CORE_SOURCES := $(CORE) source/x64_lift.c $(EMITTER) source/exoboot_handoff.c
PREOS_CORE_OBJECTS := $(patsubst source/%.c,$(BUILD_DIR)/preos/%.o,$(PREOS_CORE_SOURCES))
# Keep the AMD64-only inventory explicit: do not pull in the IA-32 lifter.
PREOS_AMD64_CORE_SOURCES := source/usir.c source/x64_lift.c $(EMITTER) source/exoboot_handoff.c
PREOS_AMD64_CORE_OBJECTS := $(patsubst source/%.c,$(BUILD_DIR)/preos/%.o,$(PREOS_AMD64_CORE_SOURCES))

$(BUILD_DIR)/preos/%.o: source/%.c $(wildcard include/skrillex/*.h) Makefile
	@mkdir -p "$(@D)"
	$(PREOS_CC) $(CPPFLAGS) $(PEDANTIC) -Os $(PREOS_ARCH_FLAGS) -ffreestanding \
		-fno-builtin -fno-stack-protector -fno-pie -DSKR_USIR_NO_HEAP=1 \
		-MMD -MP -MF "$(@:.o=.d)" -c "$<" -o "$@"

$(BUILD_DIR)/skrillex-preos-core.o: $(PREOS_CORE_OBJECTS)
	$(PREOS_CC) -nostdlib -r -no-pie -o "$@" $^

$(BUILD_DIR)/skrillex-preos-amd64-core.o: $(PREOS_AMD64_CORE_OBJECTS)
	$(PREOS_CC) -nostdlib -r -no-pie -o "$@" $^

# Optional closed diagnostic link, never used for the ordinary archive or firmware.
$(BUILD_DIR)/skrillex-preos-amd64-closed.o: $(BUILD_DIR)/skrillex-preos-amd64-core.o $(BUILD_DIR)/preos/preos_memory.o
	$(PREOS_CC) -nostdlib -r -no-pie -o "$@" $^

# Opt-in fixed proof, not a launchable payload.
$(BUILD_DIR)/preos/exoboot_p0_witness.o: source/exoboot_p0_guest.h
$(BUILD_DIR)/skrillex-preos-p0-witness.o: $(BUILD_DIR)/skrillex-preos-amd64-closed.o $(BUILD_DIR)/preos/exoboot_p0_witness.o
	$(PREOS_CC) -nostdlib -r -no-pie -o "$@" $^

-include $(PREOS_CORE_OBJECTS:.o=.d) $(BUILD_DIR)/preos/preos_memory.d $(BUILD_DIR)/preos/exoboot_p0_witness.d

$(BUILD_DIR)/x64-fx-controls: tests/x64_fx_controls_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-fx-controls-default: tests/x64_fx_controls_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-fx-controls: tests/x64_fx_controls_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-fx-controls-default: tests/x64_fx_controls_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

# Optional floating-point foundation: preserves the default guest build target.
include tools/build/x86_softfloat.mk

# Explicit guest arithmetic builds; ordinary runtime profiles stay unchanged.
include tools/build/x86_sse_softfloat.mk
include tools/build/x86_sse_unmasked.mk
include tools/build/x86_sse_approx.mk
include tools/build/x86_sse_address.mk
include tools/build/x86_sse_bits.mk

# Optional ext80 backend; does not advertise an x87 guest profile.
include tools/build/x87_softfloat.mk
include tools/build/x87_environment.mk
include tools/build/x86_sse_moves.mk
include tools/build/x86_sse_integer.mk
include tools/build/x86_sse_permute.mk
include tools/build/x64_rep.mk
# Original MMX shift/multiply and combined masked-SSE dispatch qualification.
$(BUILD_DIR)/x64-mmx-shift-multiply: tests/x64_mmx_shift_multiply_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h tests/fixtures/mmx_imm8_cases.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-shift-multiply-default: tests/x64_mmx_shift_multiply_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h tests/fixtures/mmx_imm8_cases.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/x64-mmx-shift-multiply-sse: tests/x64_mmx_shift_multiply_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h tests/fixtures/mmx_imm8_cases.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) $(BUILD_DIR)/libskrillex-softfloat.a | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(BUILD_DIR)/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-shift-multiply: tests/x64_mmx_shift_multiply_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h tests/fixtures/mmx_imm8_cases.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-shift-multiply-default: tests/x64_mmx_shift_multiply_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h tests/fixtures/mmx_imm8_cases.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-mmx-shift-multiply-sse: tests/x64_mmx_shift_multiply_regression.c tests/x64_system_sse_move_regression.c tests/fixtures/p0_busybox_strcmp.h tests/fixtures/mmx_imm8_cases.h source/linux_direct_sha256.h $(X64_TEST) $(HEADERS) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -UNDEBUG -DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_SSE_SOFTFLOAT -static $(filter-out tests/x64_system_sse_move_regression.c,$(filter %.c,$^)) $(BUILD_DIR)/aarch64/libskrillex-softfloat.a $(LDFLAGS) -o "$@"

# Explicit x87 arithmetic dispatcher; CPUID and ordinary profiles are unchanged.
include tools/build/x87_arithmetic.mk
include tools/build/stock_cpu_init.mk
include tools/build/clock_qualification.mk
include tools/build/pf_continuation.mk
include tools/build/user_gp.mk
include tools/build/privileged_gp.mk
include tools/build/cache_density.mk
include tools/build/divide_fault.mk
include tools/build/user_io.mk
include tools/build/lea_address.mk

$(BUILD_DIR)/x64-guest-memory: tests/x64_guest_memory.c source/x64_lift.c source/usir.c source/aarch64_tlb_probe.h $(HEADERS) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/x64-guest-memory: tests/x64_guest_memory.c source/x64_lift.c source/usir.c source/aarch64_emit.c source/aarch64_tlb_probe.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -UNDEBUG -static $(filter %.c,$^) $(LDFLAGS) -o "$@"

$(BUILD_DIR)/aarch64/aarch64-tlb-probe: tests/aarch64_tlb_probe.c source/aarch64_tlb_probe.h | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) -D_GNU_SOURCE -static $< $(LDFLAGS) -o "$@"

# Direct RET/JMP/CALL in the dispatcher, built the way the console runner is.
AARCH64_TESTS += x64-direct-transfer
$(BUILD_DIR)/aarch64/x64-direct-transfer: tests/x64_direct_transfer_regression.c tests/x64_paged_regression.c $(X64_TEST) $(LD16_FIXED) source/x64_native_fixed_cache_dense.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 \
		-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 \
		-DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_INLINE_MEMORY_CHECK -static -UNDEBUG \
		$(filter-out tests/x64_paged_regression.c,$(filter %.c,$^)) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

AARCH64_TESTS += x64-guest-rmw
$(BUILD_DIR)/aarch64/x64-guest-rmw: tests/x64_guest_rmw_regression.c tests/x64_paged_regression.c $(X64_TEST) $(LD16_FIXED) source/x64_native_fixed_cache_dense.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 \
		-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 \
		-DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_INLINE_MEMORY_CHECK -static -UNDEBUG \
		$(filter-out tests/x64_paged_regression.c,$(filter %.c,$^)) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

AARCH64_TESTS += x64-page-cross
$(BUILD_DIR)/aarch64/x64-page-cross: tests/x64_page_cross_regression.c tests/x64_paged_regression.c $(X64_TEST) $(LD16_FIXED) source/x64_native_fixed_cache_dense.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 \
		-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 \
		-DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_INLINE_MEMORY_CHECK -static -UNDEBUG \
		$(filter-out tests/x64_paged_regression.c,$(filter %.c,$^)) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

AARCH64_TESTS += x64-indirect-open
$(BUILD_DIR)/aarch64/x64-indirect-open: tests/x64_indirect_open_regression.c tests/x64_paged_regression.c $(X64_TEST) $(LD16_FIXED) source/x64_native_fixed_cache_dense.h $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) $(CFLAGS) $(PEDANTIC) $(LD16_NATIVE_FLAGS) -DSKR_X64_FIXED_CACHE_DENSE=1 \
		-DSKR_X64_FIXED_CACHE_2WAY=1 -DSKR_X64_FIXED_CACHE_PACKED=1 -DSKR_X64_FIXED_CACHE_MEMORY_LOOKAHEAD=1 \
		-DSKR_X64_INLINE_MEMORY=1 -DSKR_X64_INLINE_MEMORY_CHECK -static -UNDEBUG \
		$(filter-out tests/x64_paged_regression.c,$(filter %.c,$^)) $(LDFLAGS) -pthread -Wl,--gc-sections -o "$@"

AARCH64_TESTS += x64-superblock
$(BUILD_DIR)/aarch64/x64-superblock: tests/x64_superblock_regression.c source/x64_lift.c source/usir.c source/aarch64_emit.c $(HEADERS) | $(BUILD_DIR)/aarch64
	$(CROSS_CC) $(CPPFLAGS) -Isource $(CFLAGS) $(PEDANTIC) -UNDEBUG -static tests/x64_superblock_regression.c source/x64_lift.c source/usir.c source/aarch64_emit.c $(LDFLAGS) -o "$@"

# Test lists grow in the included fragments above, after the check rules were
# read; name them as prerequisites again so a clean tree builds them.
check: $(addprefix $(BUILD_DIR)/,$(HOST_TESTS))
check-aarch64: $(addprefix $(BUILD_DIR)/aarch64/,$(AARCH64_TESTS))
