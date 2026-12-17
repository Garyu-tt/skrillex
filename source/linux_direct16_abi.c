/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct16.h"

#include <limits.h>
#include <string.h>

enum {
    INPUT_BLOCK_WORDS = SKR_LINUX_DIRECT16_INPUT_HEADER_WORDS +
        SKR_LINUX_DIRECT16_DESCRIPTOR_TABLE_WORDS,
    INPUT_BLOCK_BYTES = INPUT_BLOCK_WORDS * sizeof(uint32_t)
};

static size_t word_byte(unsigned word) {
    return (size_t)word * sizeof(uint32_t);
}

static size_t input_byte(unsigned word) {
    return word_byte(word - SKR_LINUX_DIRECT16_INPUT_WORD);
}

uint32_t skr_linux_direct16_load_le32(const volatile uint8_t bytes[4]) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

uint64_t skr_linux_direct16_load_le64(const volatile uint8_t bytes[8]) {
    return (uint64_t)skr_linux_direct16_load_le32(bytes) |
           (uint64_t)skr_linux_direct16_load_le32(bytes + 4) << 32;
}

void skr_linux_direct16_store_le32(uint8_t bytes[4], uint32_t value) {
    for (unsigned index = 0; index < 4; ++index) {
        bytes[index] = (uint8_t)value;
        value >>= 8;
    }
}

void skr_linux_direct16_store_le64(uint8_t bytes[8], uint64_t value) {
    for (unsigned index = 0; index < 8; ++index) {
        bytes[index] = (uint8_t)value;
        value >>= 8;
    }
}

uint32_t skr_linux_direct16_crc32c(const void *bytes, size_t size) {
    if (!bytes && size) return 0;
    const uint8_t *input = bytes;
    uint32_t crc = ~UINT32_C(0);
    for (size_t byte = 0; byte < size; ++byte) {
        crc ^= input[byte];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = crc >> 1 ^ ((UINT32_C(0) - (crc & 1u)) &
                              UINT32_C(0x82f63b78));
    }
    return ~crc;
}

uint32_t skr_linux_direct16_crc32c_words_le(const uint32_t *words,
                                           size_t word_count) {
    if (!words && word_count) return 0;
    uint32_t crc = ~UINT32_C(0);
    for (size_t index = 0; index < word_count; ++index) {
        uint32_t value = words[index];
        for (unsigned byte = 0; byte < 4; ++byte) {
            crc ^= (uint8_t)value;
            value >>= 8;
            for (unsigned bit = 0; bit < 8; ++bit)
                crc = crc >> 1 ^ ((UINT32_C(0) - (crc & 1u)) &
                                  UINT32_C(0x82f63b78));
        }
    }
    return ~crc;
}

static uint64_t report_u64(const SkrLinuxDirect16Report *report,
                           unsigned low_word) {
    return (uint64_t)report->words[low_word] |
           (uint64_t)report->words[low_word + 1] << 32;
}

static int report_shape_valid(const SkrLinuxDirect16Report *report) {
    if (!report || report->words[SKR_LD16_R_MAGIC] !=
            SKR_LINUX_DIRECT16_REPORT_MAGIC ||
        report->words[SKR_LD16_R_ABI_VERSION] !=
            SKR_LINUX_DIRECT16_ABI_VERSION ||
        report->words[SKR_LD16_R_WORD_COUNT] !=
            SKR_LINUX_DIRECT16_REPORT_WORDS ||
        report->words[SKR_LD16_R_PROFILE] !=
            SKR_LINUX_DIRECT16_PROFILE ||
        report->words[SKR_LD16_R_GENERATION] !=
            SKR_LINUX_DIRECT16_GENERATION ||
        report->words[SKR_LD16_R_FLAGS] &
            ~SKR_LINUX_DIRECT16_REPORT_F_ALLOWED ||
        !report->words[SKR_LD16_R_DESCRIPTOR_COUNT] ||
        report->words[SKR_LD16_R_DESCRIPTOR_COUNT] >
            SKR_LINUX_DIRECT16_MAX_DESCRIPTORS ||
        !report_u64(report, SKR_LD16_R_LEASE_GENERATION_LO))
        return 0;
    uint32_t digest = 0;
    for (unsigned index = 0; index < 8; ++index)
        digest |= report->words[SKR_LD16_R_LEASE_DIGEST + index];
    if (!digest) return 0;
    for (unsigned word = SKR_LD16_R_RESERVED_START;
         word < SKR_LD16_R_CRC32C; ++word)
        if (report->words[word]) return 0;

    const uint32_t flags = report->words[SKR_LD16_R_FLAGS];
    if (flags & SKR_LINUX_DIRECT16_REPORT_F_LAYOUT) {
        const uint64_t total = report_u64(
            report, SKR_LD16_R_TOTAL_USABLE_LO);
        const uint64_t guest_end = report_u64(
            report, SKR_LD16_R_GUEST_END_LO);
        const uint64_t boot_end = report_u64(
            report, SKR_LD16_R_BOOT_REQUIRED_END_LO);
        const uint64_t maximum_physical_end = report_u64(
            report, SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO);
        const uint64_t initrd_address =
            report->words[SKR_LD16_R_INITRD_ADDRESS];
        const uint64_t initrd_size =
            report->words[SKR_LD16_R_INITRD_BYTES];
        const uint64_t initrd_end = initrd_address + initrd_size;
        const uint64_t initrd_rounded_end = (initrd_end +
            SKR_LINUX_DIRECT16_PAGE_BYTES - 1u) &
            ~(uint64_t)(SKR_LINUX_DIRECT16_PAGE_BYTES - 1u);
        const int initrd_below_kernel =
            initrd_address >= UINT64_C(0x00100000) &&
            initrd_rounded_end <= SKR_LINUX_DIRECT16_KERNEL_BASE;
        const int initrd_above_kernel = initrd_address >= boot_end;
        if (!total || !guest_end || total > guest_end ||
            total & (SKR_LINUX_DIRECT16_ALIGNMENT - 1u) ||
            guest_end & (SKR_LINUX_DIRECT16_ALIGNMENT - 1u) ||
            guest_end > SKR_LINUX_DIRECT16_GUEST_ADDRESS_LIMIT ||
            guest_end > SKR_LINUX_DIRECT16_GUEST_POLICY_LIMIT ||
            !boot_end ||
            boot_end < SKR_LINUX_DIRECT16_KERNEL_BASE ||
            boot_end > guest_end ||
            boot_end & (SKR_LINUX_DIRECT16_ALIGNMENT - 1u) ||
            !initrd_address || !initrd_size ||
            initrd_address & (SKR_LINUX_DIRECT16_PAGE_BYTES - 1u) ||
            initrd_end > guest_end || initrd_rounded_end > guest_end ||
            (!initrd_below_kernel && !initrd_above_kernel) ||
            !maximum_physical_end ||
            !report->words[SKR_LD16_R_E820_COUNT] ||
            report->words[SKR_LD16_R_E820_COUNT] >
                SKR_LINUX_DIRECT16_E820_MAX_ENTRIES ||
            report->words[SKR_LD16_R_PD_COUNT] !=
                SKR_LINUX_DIRECT16_PD_COUNT ||
            report->words[SKR_LD16_R_PML4] !=
                SKR_LINUX_DIRECT16_PML4 ||
            report->words[SKR_LD16_R_PDPT] !=
                SKR_LINUX_DIRECT16_PDPT ||
            report->words[SKR_LD16_R_PD0] != SKR_LINUX_DIRECT16_PD0 ||
            report->words[SKR_LD16_R_PD1] != SKR_LINUX_DIRECT16_PD1 ||
            report->words[SKR_LD16_R_PD2] != SKR_LINUX_DIRECT16_PD2 ||
            report->words[SKR_LD16_R_PD3] != SKR_LINUX_DIRECT16_PD3)
            return 0;
        if ((flags & SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE) &&
            total < SKR_LINUX_DIRECT16_INSTALLER_BYTES)
            return 0;
        if ((flags & SKR_LINUX_DIRECT16_REPORT_F_TARGET_3GIB) &&
            (!(flags & SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE) ||
             total < SKR_LINUX_DIRECT16_TARGET_BYTES))
            return 0;
    } else if (flags &
               (SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE |
                SKR_LINUX_DIRECT16_REPORT_F_TARGET_3GIB)) {
        return 0;
    }
    return 1;
}

SkrLinuxDirect16Status skr_linux_direct16_report_finalize(
    SkrLinuxDirect16Report *report) {
    if (!report) return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    SkrLinuxDirect16Report candidate = *report;
    if (!report_shape_valid(&candidate))
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
    candidate.words[SKR_LD16_R_CRC32C] =
        skr_linux_direct16_crc32c_words_le(
            candidate.words, SKR_LINUX_DIRECT16_REPORT_CRC_WORD);
    *report = candidate;
    return SKR_LINUX_DIRECT16_OK;
}

int skr_linux_direct16_report_valid(const SkrLinuxDirect16Report *report) {
    return report_shape_valid(report) &&
        report->words[SKR_LD16_R_CRC32C] ==
            skr_linux_direct16_crc32c_words_le(
                report->words, SKR_LINUX_DIRECT16_REPORT_CRC_WORD);
}

SkrLinuxDirect16Status skr_linux_direct16_report_encode(
    const SkrLinuxDirect16Report *report, uint8_t *wire, size_t wire_size) {
    if (!wire || wire_size < SKR_LINUX_DIRECT16_REPORT_WORDS *
            sizeof(uint32_t))
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    if (!skr_linux_direct16_report_valid(report))
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
    uint8_t encoded[SKR_LINUX_DIRECT16_REPORT_WORDS * sizeof(uint32_t)];
    for (unsigned word = 0; word < SKR_LINUX_DIRECT16_REPORT_WORDS; ++word)
        skr_linux_direct16_store_le32(
            encoded + word * sizeof(uint32_t), report->words[word]);
    memcpy(wire, encoded, sizeof encoded);
    return SKR_LINUX_DIRECT16_OK;
}

SkrLinuxDirect16Status skr_linux_direct16_report_decode(
    const volatile uint8_t *wire, size_t wire_size,
    SkrLinuxDirect16Report *report) {
    if (!wire || wire_size < SKR_LINUX_DIRECT16_REPORT_WORDS *
            sizeof(uint32_t) || !report)
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    SkrLinuxDirect16Report candidate;
    for (unsigned word = 0; word < SKR_LINUX_DIRECT16_REPORT_WORDS; ++word)
        candidate.words[word] = skr_linux_direct16_load_le32(
            wire + word * sizeof(uint32_t));
    if (!skr_linux_direct16_report_valid(&candidate))
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
    *report = candidate;
    return SKR_LINUX_DIRECT16_OK;
}

static int range_end(uint64_t base, uint64_t bytes, uint64_t *end) {
    if (!bytes || bytes > UINT64_MAX - base) return 0;
    *end = base + bytes;
    return 1;
}

static int ranges_overlap(uint64_t a, uint64_t a_end,
                          uint64_t b, uint64_t b_end) {
    return a < b_end && b < a_end;
}

static int aligned_2m(uint64_t value) {
    return !(value & (SKR_LINUX_DIRECT16_ALIGNMENT - 1u));
}

static int digest_nonzero(const uint32_t digest[8]) {
    uint32_t combined = 0;
    for (unsigned index = 0; index < 8; ++index) combined |= digest[index];
    return combined != 0;
}

static SkrLinuxDirect16Status validate_asset(uint64_t address, uint64_t bytes,
                                             uint64_t reservation,
                                             uint64_t *reservation_end) {
    if (!address || !bytes || !reservation || bytes > reservation)
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
    if (!aligned_2m(address) || !aligned_2m(reservation))
        return SKR_LINUX_DIRECT16_UNALIGNED;
    if (reservation > UINTPTR_MAX - address)
        return SKR_LINUX_DIRECT16_RANGE;
    if (!range_end(address, reservation, reservation_end))
        return SKR_LINUX_DIRECT16_RANGE;
    return SKR_LINUX_DIRECT16_OK;
}

static SkrLinuxDirect16Status validate_contract(
    uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
    uint64_t *total_usable, uint64_t *guest_end) {
    if (!runtime || !inputs || !inputs->ram ||
        inputs->ram_count < 1 ||
        inputs->ram_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS)
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    if (!aligned_2m(runtime)) return SKR_LINUX_DIRECT16_UNALIGNED;
    if (inputs->generation != SKR_LINUX_DIRECT16_GENERATION || inputs->flags ||
        !inputs->lease_generation || !digest_nonzero(inputs->lease_digest))
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;

    uint64_t runtime_end;
    if (runtime > UINTPTR_MAX - SKR_LINUX_DIRECT16_RUNTIME_BYTES ||
        !range_end(runtime, SKR_LINUX_DIRECT16_RUNTIME_BYTES, &runtime_end))
        return SKR_LINUX_DIRECT16_RANGE;

    const uint64_t kernel = (uintptr_t)inputs->kernel;
    const uint64_t initramfs = (uintptr_t)inputs->initramfs;
    uint64_t kernel_end;
    uint64_t initramfs_end;
    SkrLinuxDirect16Status status = validate_asset(
        kernel, inputs->kernel_size, inputs->kernel_reservation_size,
        &kernel_end);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    status = validate_asset(initramfs, inputs->initramfs_size,
                            inputs->initramfs_reservation_size,
                            &initramfs_end);
    if (status != SKR_LINUX_DIRECT16_OK) return status;

    if (ranges_overlap(runtime, runtime_end, kernel, kernel_end) ||
        ranges_overlap(runtime, runtime_end, initramfs, initramfs_end) ||
        ranges_overlap(kernel, kernel_end, initramfs, initramfs_end))
        return SKR_LINUX_DIRECT16_OVERLAP;

    const uint64_t storage = (uintptr_t)inputs->storage_service;
    uint64_t storage_end = 0;
    const int has_storage = storage || inputs->storage_service_reservation_size ||
        inputs->storage_generation;
    if (has_storage) {
        if (!storage || !inputs->storage_service_reservation_size ||
            !inputs->storage_generation ||
            inputs->storage_service_reservation_size <
                SKR_LINUX_DIRECT16_ALIGNMENT)
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        if (!aligned_2m(storage) ||
            !aligned_2m(inputs->storage_service_reservation_size))
            return SKR_LINUX_DIRECT16_UNALIGNED;
        if (inputs->storage_service_reservation_size > UINTPTR_MAX - storage)
            return SKR_LINUX_DIRECT16_RANGE;
        if (!range_end(storage, inputs->storage_service_reservation_size,
                       &storage_end))
            return SKR_LINUX_DIRECT16_RANGE;
        if (ranges_overlap(runtime, runtime_end, storage, storage_end) ||
            ranges_overlap(kernel, kernel_end, storage, storage_end) ||
            ranges_overlap(initramfs, initramfs_end, storage, storage_end))
            return SKR_LINUX_DIRECT16_OVERLAP;
    }

    uint64_t total = 0;
    uint64_t previous_guest_end = 0;
    for (size_t index = 0; index < inputs->ram_count; ++index) {
        const SkrLinuxDirect16RamDescriptor *descriptor = &inputs->ram[index];
        if (descriptor->flags || descriptor->reserved || !descriptor->bytes ||
            !descriptor->backing_physical)
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        if (!aligned_2m(descriptor->guest_base) ||
            !aligned_2m(descriptor->backing_physical) ||
            !aligned_2m(descriptor->bytes))
            return SKR_LINUX_DIRECT16_UNALIGNED;
        uint64_t this_guest_end;
        uint64_t this_physical_end;
        if (!range_end(descriptor->guest_base, descriptor->bytes,
                       &this_guest_end) ||
            !range_end(descriptor->backing_physical, descriptor->bytes,
                       &this_physical_end))
            return SKR_LINUX_DIRECT16_RANGE;
        if (this_guest_end > SKR_LINUX_DIRECT16_GUEST_ADDRESS_LIMIT ||
            this_guest_end > SKR_LINUX_DIRECT16_GUEST_POLICY_LIMIT ||
            descriptor->bytes > SIZE_MAX)
            return SKR_LINUX_DIRECT16_RANGE;
        if ((!index && descriptor->guest_base) ||
            (index && (descriptor->guest_base < previous_guest_end ||
                       descriptor->guest_base - previous_guest_end <
                           SKR_LINUX_DIRECT16_ALIGNMENT)))
            return index ? SKR_LINUX_DIRECT16_OVERLAP :
                           SKR_LINUX_DIRECT16_INVALID_CONTRACT;
        if (descriptor->bytes > UINT64_MAX - total)
            return SKR_LINUX_DIRECT16_RANGE;
        total += descriptor->bytes;
        previous_guest_end = this_guest_end;

        if (ranges_overlap(descriptor->backing_physical, this_physical_end,
                           runtime, runtime_end) ||
            ranges_overlap(descriptor->backing_physical, this_physical_end,
                           kernel, kernel_end) ||
            ranges_overlap(descriptor->backing_physical, this_physical_end,
                           initramfs, initramfs_end) ||
            (has_storage && ranges_overlap(
                descriptor->backing_physical, this_physical_end,
                storage, storage_end)))
            return SKR_LINUX_DIRECT16_OVERLAP;

        for (size_t earlier = 0; earlier < index; ++earlier) {
            uint64_t earlier_end;
            if (!range_end(inputs->ram[earlier].backing_physical,
                           inputs->ram[earlier].bytes, &earlier_end))
                return SKR_LINUX_DIRECT16_RANGE;
            if (ranges_overlap(descriptor->backing_physical,
                               this_physical_end,
                               inputs->ram[earlier].backing_physical,
                               earlier_end))
                return SKR_LINUX_DIRECT16_OVERLAP;
        }
    }
    if (total < SKR_LINUX_DIRECT16_INSTALLER_BYTES)
        return SKR_LINUX_DIRECT16_CAPACITY;
    *total_usable = total;
    *guest_end = previous_guest_end;
    return SKR_LINUX_DIRECT16_OK;
}

static void put_word(uint8_t *mailbox, unsigned word, uint32_t value) {
    skr_linux_direct16_store_le32(mailbox + word_byte(word), value);
}

static void put_u64(uint8_t *mailbox, unsigned low_word, uint64_t value) {
    put_word(mailbox, low_word, (uint32_t)value);
    put_word(mailbox, low_word + 1, (uint32_t)(value >> 32));
}

static void encode_descriptor(uint8_t *bytes,
                              const SkrLinuxDirect16RamDescriptor *descriptor) {
    skr_linux_direct16_store_le64(bytes, descriptor->guest_base);
    skr_linux_direct16_store_le64(bytes + 8, descriptor->backing_physical);
    skr_linux_direct16_store_le64(bytes + 16, descriptor->bytes);
    skr_linux_direct16_store_le32(bytes + 24, descriptor->flags);
    skr_linux_direct16_store_le32(bytes + 28, descriptor->reserved);
}

SkrLinuxDirect16Status skr_linux_direct16_encode_inputs(
    uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
    uint8_t *mailbox, size_t mailbox_size) {
    if (!mailbox || mailbox_size < SKR_LINUX_DIRECT16_MAILBOX_BYTES)
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;
    uint64_t total;
    uint64_t guest_end;
    SkrLinuxDirect16Status status =
        validate_contract(runtime, inputs, &total, &guest_end);
    if (status != SKR_LINUX_DIRECT16_OK) return status;

    uint64_t runtime_end;
    if (!range_end(runtime, SKR_LINUX_DIRECT16_RUNTIME_BYTES, &runtime_end))
        return SKR_LINUX_DIRECT16_RANGE;
    const uint64_t stop_address = (uint64_t)runtime +
        SKR_LINUX_DIRECT16_MAILBOX_OFFSET +
        word_byte(SKR_LINUX_DIRECT16_STOP_WORD);
    if (stop_address + sizeof(uint32_t) > runtime_end)
        return SKR_LINUX_DIRECT16_RANGE;

    uint8_t encoded[SKR_LINUX_DIRECT16_MAILBOX_BYTES];
    memcpy(encoded, mailbox, sizeof encoded);
    memset(encoded + word_byte(SKR_LINUX_DIRECT16_INPUT_WORD), 0,
           INPUT_BLOCK_BYTES);
    memset(encoded + word_byte(SKR_LINUX_DIRECT16_STOP_WORD), 0,
           sizeof(uint32_t));

    put_word(encoded, SKR_LD16_I_MAGIC, SKR_LINUX_DIRECT16_INPUT_MAGIC);
    put_word(encoded, SKR_LD16_I_ABI_VERSION,
             SKR_LINUX_DIRECT16_ABI_VERSION);
    put_word(encoded, SKR_LD16_I_HEADER_WORDS,
             SKR_LINUX_DIRECT16_INPUT_HEADER_WORDS);
    put_word(encoded, SKR_LD16_I_PROFILE, SKR_LINUX_DIRECT16_PROFILE);
    put_word(encoded, SKR_LD16_I_GENERATION, inputs->generation);
    put_word(encoded, SKR_LD16_I_FLAGS, inputs->flags);
    put_word(encoded, SKR_LD16_I_DESCRIPTOR_COUNT,
             (uint32_t)inputs->ram_count);
    put_word(encoded, SKR_LD16_I_DESCRIPTOR_STRIDE,
             SKR_LINUX_DIRECT16_DESCRIPTOR_WORDS);
    put_u64(encoded, SKR_LD16_I_TOTAL_USABLE_LO, total);
    put_u64(encoded, SKR_LD16_I_GUEST_END_LO, guest_end);
    put_u64(encoded, SKR_LD16_I_LEASE_GENERATION_LO,
            inputs->lease_generation);
    for (unsigned index = 0; index < 8; ++index)
        put_word(encoded, SKR_LD16_I_LEASE_DIGEST + index,
                 inputs->lease_digest[index]);
    put_u64(encoded, SKR_LD16_I_KERNEL_POINTER_LO,
            (uintptr_t)inputs->kernel);
    put_u64(encoded, SKR_LD16_I_KERNEL_BYTES_LO, inputs->kernel_size);
    put_u64(encoded, SKR_LD16_I_KERNEL_RESERVATION_LO,
            inputs->kernel_reservation_size);
    put_u64(encoded, SKR_LD16_I_INITRAMFS_POINTER_LO,
            (uintptr_t)inputs->initramfs);
    put_u64(encoded, SKR_LD16_I_INITRAMFS_BYTES_LO,
            inputs->initramfs_size);
    put_u64(encoded, SKR_LD16_I_INITRAMFS_RESERVATION_LO,
            inputs->initramfs_reservation_size);
    put_u64(encoded, SKR_LD16_I_STORAGE_POINTER_LO,
            (uintptr_t)inputs->storage_service);
    put_u64(encoded, SKR_LD16_I_STORAGE_RESERVATION_LO,
            inputs->storage_service_reservation_size);
    put_u64(encoded, SKR_LD16_I_STORAGE_GENERATION_LO,
            inputs->storage_generation);
    put_u64(encoded, SKR_LD16_I_STOP_POINTER_LO, stop_address);
    put_word(encoded, SKR_LD16_I_STOP_VALUE,
             SKR_LINUX_DIRECT16_STOP_VALUE);

    uint8_t *descriptor_bytes = encoded +
        word_byte(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD);
    for (size_t index = 0; index < inputs->ram_count; ++index)
        encode_descriptor(descriptor_bytes +
                              index * SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES,
                          &inputs->ram[index]);
    const uint32_t descriptor_crc = skr_linux_direct16_crc32c(
        descriptor_bytes,
        inputs->ram_count * SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES);
    put_word(encoded, SKR_LD16_I_DESCRIPTOR_CRC32C, descriptor_crc);
    put_word(encoded, SKR_LD16_I_INPUT_CRC32C, 0);
    const uint32_t input_crc = skr_linux_direct16_crc32c(
        encoded + word_byte(SKR_LINUX_DIRECT16_INPUT_WORD),
        INPUT_BLOCK_BYTES);
    put_word(encoded, SKR_LD16_I_INPUT_CRC32C, input_crc);

    memcpy(mailbox, encoded, sizeof encoded);
    return SKR_LINUX_DIRECT16_OK;
}

static uint32_t get_input_word(const uint8_t input[INPUT_BLOCK_BYTES],
                               unsigned word) {
    return skr_linux_direct16_load_le32(input + input_byte(word));
}

static uint64_t get_input_u64(const uint8_t input[INPUT_BLOCK_BYTES],
                              unsigned low_word) {
    return (uint64_t)get_input_word(input, low_word) |
           (uint64_t)get_input_word(input, low_word + 1) << 32;
}

static void decode_descriptor(const uint8_t *bytes,
                              SkrLinuxDirect16RamDescriptor *descriptor) {
    *descriptor = (SkrLinuxDirect16RamDescriptor) {
        .guest_base = skr_linux_direct16_load_le64(bytes),
        .backing_physical = skr_linux_direct16_load_le64(bytes + 8),
        .bytes = skr_linux_direct16_load_le64(bytes + 16),
        .flags = skr_linux_direct16_load_le32(bytes + 24),
        .reserved = skr_linux_direct16_load_le32(bytes + 28)
    };
}

static int to_pointer_and_size(uint64_t address, uint64_t bytes,
                               const uint8_t **pointer, size_t *size) {
    if (address > UINTPTR_MAX || bytes > SIZE_MAX) return 0;
    *pointer = (const uint8_t *)(uintptr_t)address;
    *size = (size_t)bytes;
    return 1;
}

SkrLinuxDirect16Status skr_linux_direct16_decode_inputs(
    uintptr_t runtime, volatile uint8_t *mailbox, size_t mailbox_size,
    SkrLinuxDirect16Inputs *inputs,
    SkrLinuxDirect16RamDescriptor descriptors[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS],
    volatile uint8_t **stop) {
    if (!mailbox || mailbox_size < SKR_LINUX_DIRECT16_MAILBOX_BYTES ||
        !inputs || !descriptors || !stop)
        return SKR_LINUX_DIRECT16_INVALID_ARGUMENT;

    uint8_t input[INPUT_BLOCK_BYTES];
    const size_t input_offset = word_byte(SKR_LINUX_DIRECT16_INPUT_WORD);
    for (size_t index = 0; index < sizeof input; ++index)
        input[index] = mailbox[input_offset + index];

    if (get_input_word(input, SKR_LD16_I_MAGIC) !=
            SKR_LINUX_DIRECT16_INPUT_MAGIC ||
        get_input_word(input, SKR_LD16_I_ABI_VERSION) !=
            SKR_LINUX_DIRECT16_ABI_VERSION ||
        get_input_word(input, SKR_LD16_I_HEADER_WORDS) !=
            SKR_LINUX_DIRECT16_INPUT_HEADER_WORDS ||
        get_input_word(input, SKR_LD16_I_PROFILE) !=
            SKR_LINUX_DIRECT16_PROFILE ||
        get_input_word(input, SKR_LD16_I_GENERATION) !=
            SKR_LINUX_DIRECT16_GENERATION ||
        get_input_word(input, SKR_LD16_I_FLAGS) ||
        get_input_word(input, SKR_LD16_I_DESCRIPTOR_STRIDE) !=
            SKR_LINUX_DIRECT16_DESCRIPTOR_WORDS ||
        get_input_word(input, SKR_LD16_I_RESERVED_205) ||
        get_input_word(input, SKR_LD16_I_RESERVED_206) ||
        get_input_word(input, SKR_LD16_I_RESERVED_207))
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;

    const uint32_t descriptor_count =
        get_input_word(input, SKR_LD16_I_DESCRIPTOR_COUNT);
    if (!descriptor_count ||
        descriptor_count > SKR_LINUX_DIRECT16_MAX_DESCRIPTORS)
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;
    const size_t active_descriptor_bytes =
        descriptor_count * SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES;
    const uint8_t *descriptor_bytes = input +
        input_byte(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD);
    for (size_t index = active_descriptor_bytes;
         index < SKR_LINUX_DIRECT16_DESCRIPTOR_TABLE_WORDS * sizeof(uint32_t);
         ++index)
        if (descriptor_bytes[index])
            return SKR_LINUX_DIRECT16_INVALID_CONTRACT;

    const uint32_t expected_descriptor_crc =
        get_input_word(input, SKR_LD16_I_DESCRIPTOR_CRC32C);
    if (expected_descriptor_crc != skr_linux_direct16_crc32c(
            descriptor_bytes, active_descriptor_bytes))
        return SKR_LINUX_DIRECT16_CRC_MISMATCH;
    const uint32_t expected_input_crc =
        get_input_word(input, SKR_LD16_I_INPUT_CRC32C);
    skr_linux_direct16_store_le32(
        input + input_byte(SKR_LD16_I_INPUT_CRC32C), 0);
    if (expected_input_crc !=
        skr_linux_direct16_crc32c(input, sizeof input))
        return SKR_LINUX_DIRECT16_CRC_MISMATCH;

    SkrLinuxDirect16RamDescriptor decoded[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS] = {{0}};
    for (size_t index = 0; index < descriptor_count; ++index)
        decode_descriptor(descriptor_bytes +
                              index * SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES,
                          &decoded[index]);

    const uint64_t kernel_address =
        get_input_u64(input, SKR_LD16_I_KERNEL_POINTER_LO);
    const uint64_t kernel_bytes =
        get_input_u64(input, SKR_LD16_I_KERNEL_BYTES_LO);
    const uint64_t kernel_reservation =
        get_input_u64(input, SKR_LD16_I_KERNEL_RESERVATION_LO);
    const uint64_t initramfs_address =
        get_input_u64(input, SKR_LD16_I_INITRAMFS_POINTER_LO);
    const uint64_t initramfs_bytes =
        get_input_u64(input, SKR_LD16_I_INITRAMFS_BYTES_LO);
    const uint64_t initramfs_reservation =
        get_input_u64(input, SKR_LD16_I_INITRAMFS_RESERVATION_LO);
    const uint64_t storage_address =
        get_input_u64(input, SKR_LD16_I_STORAGE_POINTER_LO);
    const uint64_t storage_reservation =
        get_input_u64(input, SKR_LD16_I_STORAGE_RESERVATION_LO);
    const uint64_t storage_generation =
        get_input_u64(input, SKR_LD16_I_STORAGE_GENERATION_LO);

    const uint8_t *kernel_pointer;
    const uint8_t *initramfs_pointer;
    size_t kernel_size;
    size_t kernel_reservation_size;
    size_t initramfs_size;
    size_t initramfs_reservation_size;
    if (!to_pointer_and_size(kernel_address, kernel_bytes,
                             &kernel_pointer, &kernel_size) ||
        !to_pointer_and_size(kernel_address, kernel_reservation,
                             &kernel_pointer, &kernel_reservation_size) ||
        !to_pointer_and_size(initramfs_address, initramfs_bytes,
                             &initramfs_pointer, &initramfs_size) ||
        !to_pointer_and_size(initramfs_address, initramfs_reservation,
                             &initramfs_pointer,
                             &initramfs_reservation_size) ||
        storage_address > UINTPTR_MAX || storage_reservation > SIZE_MAX)
        return SKR_LINUX_DIRECT16_RANGE;

    SkrLinuxDirect16Inputs decoded_inputs = {
        .kernel = kernel_pointer,
        .kernel_size = kernel_size,
        .kernel_reservation_size = kernel_reservation_size,
        .initramfs = initramfs_pointer,
        .initramfs_size = initramfs_size,
        .initramfs_reservation_size = initramfs_reservation_size,
        .storage_service = (const volatile uint8_t *)(uintptr_t)storage_address,
        .storage_service_reservation_size = (size_t)storage_reservation,
        .storage_generation = storage_generation,
        .ram = decoded,
        .ram_count = descriptor_count,
        .lease_generation = get_input_u64(
            input, SKR_LD16_I_LEASE_GENERATION_LO),
        .generation = get_input_word(input, SKR_LD16_I_GENERATION),
        .flags = get_input_word(input, SKR_LD16_I_FLAGS),
        .descriptor_crc32c = expected_descriptor_crc,
        .input_crc32c = expected_input_crc
    };
    for (unsigned index = 0; index < 8; ++index)
        decoded_inputs.lease_digest[index] =
            get_input_word(input, SKR_LD16_I_LEASE_DIGEST + index);

    uint64_t total;
    uint64_t guest_end;
    SkrLinuxDirect16Status status =
        validate_contract(runtime, &decoded_inputs, &total, &guest_end);
    if (status != SKR_LINUX_DIRECT16_OK) return status;
    if (total != get_input_u64(input, SKR_LD16_I_TOTAL_USABLE_LO) ||
        guest_end != get_input_u64(input, SKR_LD16_I_GUEST_END_LO))
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;

    uint64_t runtime_end;
    if (!range_end(runtime, SKR_LINUX_DIRECT16_RUNTIME_BYTES, &runtime_end))
        return SKR_LINUX_DIRECT16_RANGE;
    const uint64_t expected_stop = (uint64_t)runtime +
        SKR_LINUX_DIRECT16_MAILBOX_OFFSET +
        word_byte(SKR_LINUX_DIRECT16_STOP_WORD);
    if (expected_stop + sizeof(uint32_t) > runtime_end ||
        get_input_u64(input, SKR_LD16_I_STOP_POINTER_LO) != expected_stop ||
        get_input_word(input, SKR_LD16_I_STOP_VALUE) !=
            SKR_LINUX_DIRECT16_STOP_VALUE)
        return SKR_LINUX_DIRECT16_INVALID_CONTRACT;

    memcpy(descriptors, decoded, sizeof decoded);
    decoded_inputs.ram = descriptors;
    *inputs = decoded_inputs;
    *stop = mailbox + word_byte(SKR_LINUX_DIRECT16_STOP_WORD);
    return SKR_LINUX_DIRECT16_OK;
}

volatile uint8_t *skr_linux_direct16_write_stop_word(
    volatile uint8_t *mailbox, size_t mailbox_size) {
    if (!mailbox || mailbox_size < SKR_LINUX_DIRECT16_MAILBOX_BYTES)
        return NULL;
    volatile uint8_t *stop = mailbox +
        word_byte(SKR_LINUX_DIRECT16_STOP_WORD);
    uint32_t value = SKR_LINUX_DIRECT16_STOP_VALUE;
    for (unsigned index = 0; index < 4; ++index) {
        stop[index] = (uint8_t)value;
        value >>= 8;
    }
    return stop;
}

const char *skr_linux_direct16_status_name(SkrLinuxDirect16Status status) {
    switch (status) {
    case SKR_LINUX_DIRECT16_OK: return "ok";
    case SKR_LINUX_DIRECT16_INVALID_ARGUMENT: return "invalid_argument";
    case SKR_LINUX_DIRECT16_INVALID_CONTRACT: return "invalid_contract";
    case SKR_LINUX_DIRECT16_CRC_MISMATCH: return "crc_mismatch";
    case SKR_LINUX_DIRECT16_UNALIGNED: return "unaligned";
    case SKR_LINUX_DIRECT16_RANGE: return "range";
    case SKR_LINUX_DIRECT16_OVERLAP: return "overlap";
    case SKR_LINUX_DIRECT16_CAPACITY: return "capacity";
    case SKR_LINUX_DIRECT16_IMAGE_REJECTED: return "image_rejected";
    case SKR_LINUX_DIRECT16_NO_SPACE: return "no_space";
    case SKR_LINUX_DIRECT16_MACHINE_REJECTED: return "machine_rejected";
    default: return "unknown";
    }
}
