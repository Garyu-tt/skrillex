/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_direct16.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define RUNTIME_BASE UINT64_C(0x80000000)
#define KERNEL_POINTER UINT64_C(0x90000000)
#define INITRAMFS_POINTER UINT64_C(0x92000000)
#define STORAGE_POINTER UINT64_C(0x92400000)

enum {
    KERNEL_BYTES = 0x01088200,
    KERNEL_RESERVATION = 0x01200000,
    INITRAMFS_BYTES = 209,
    INITRAMFS_RESERVATION = 0x00200000,
    STORAGE_RESERVATION = 0x00200000,
    INPUT_BLOCK_BYTES =
        (SKR_LINUX_DIRECT16_INPUT_HEADER_WORDS +
         SKR_LINUX_DIRECT16_DESCRIPTOR_TABLE_WORDS) * 4
};

static size_t word_byte(unsigned word) {
    return (size_t)word * 4;
}

static void make_vector(SkrLinuxDirect16RamDescriptor descriptors[3]) {
    for (unsigned index = 0; index < 3; ++index) {
        descriptors[index] = (SkrLinuxDirect16RamDescriptor) {
            .guest_base = (uint64_t)index * UINT64_C(0x20200000),
            .backing_physical = UINT64_C(0x100000000) +
                (uint64_t)index * UINT64_C(0x20000000),
            .bytes = UINT64_C(0x20000000)
        };
    }
}

static SkrLinuxDirect16Inputs make_inputs(
    SkrLinuxDirect16RamDescriptor *descriptors, size_t count) {
    SkrLinuxDirect16Inputs inputs = {
        .kernel = (const uint8_t *)(uintptr_t)KERNEL_POINTER,
        .kernel_size = KERNEL_BYTES,
        .kernel_reservation_size = KERNEL_RESERVATION,
        .initramfs = (const uint8_t *)(uintptr_t)INITRAMFS_POINTER,
        .initramfs_size = INITRAMFS_BYTES,
        .initramfs_reservation_size = INITRAMFS_RESERVATION,
        .storage_service =
            (const volatile uint8_t *)(uintptr_t)STORAGE_POINTER,
        .storage_service_reservation_size = STORAGE_RESERVATION,
        .storage_generation = 7,
        .ram = descriptors,
        .ram_count = count,
        .lease_generation = UINT64_C(0x1122334455667788),
        .generation = SKR_LINUX_DIRECT16_GENERATION
    };
    for (unsigned index = 0; index < 8; ++index)
        inputs.lease_digest[index] = UINT32_C(0x10203040) + index;
    return inputs;
}

static void recompute_input_crc(uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES]) {
    skr_linux_direct16_store_le32(
        mailbox + word_byte(SKR_LD16_I_INPUT_CRC32C), 0);
    const uint32_t crc = skr_linux_direct16_crc32c(
        mailbox + word_byte(SKR_LINUX_DIRECT16_INPUT_WORD),
        INPUT_BLOCK_BYTES);
    skr_linux_direct16_store_le32(
        mailbox + word_byte(SKR_LD16_I_INPUT_CRC32C), crc);
}

static void recompute_descriptor_and_input_crc(
    uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES]) {
    const uint32_t count = skr_linux_direct16_load_le32(
        mailbox + word_byte(SKR_LD16_I_DESCRIPTOR_COUNT));
    const uint32_t crc = skr_linux_direct16_crc32c(
        mailbox + word_byte(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD),
        (size_t)count * SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES);
    skr_linux_direct16_store_le32(
        mailbox + word_byte(SKR_LD16_I_DESCRIPTOR_CRC32C), crc);
    recompute_input_crc(mailbox);
}

static void verify_codec_and_crc(void) {
    uint8_t bytes[8];
    skr_linux_direct16_store_le64(bytes, UINT64_C(0x8877665544332211));
    const uint8_t expected[] = {0x11, 0x22, 0x33, 0x44,
                                0x55, 0x66, 0x77, 0x88};
    assert(!memcmp(bytes, expected, sizeof bytes));
    assert(skr_linux_direct16_load_le32(bytes) == UINT32_C(0x44332211));
    assert(skr_linux_direct16_load_le64(bytes) ==
           UINT64_C(0x8877665544332211));
    assert(skr_linux_direct16_crc32c("123456789", 9) ==
           UINT32_C(0xe3069283));
    const uint32_t words[] = {UINT32_C(0x34333231),
                              UINT32_C(0x38373635)};
    assert(skr_linux_direct16_crc32c_words_le(words, 2) ==
           UINT32_C(0x6087809a));
}

static SkrLinuxDirect16Report make_report(void) {
    SkrLinuxDirect16Report report = {0};
    uint32_t *words = report.words;
    words[SKR_LD16_R_MAGIC] = SKR_LINUX_DIRECT16_REPORT_MAGIC;
    words[SKR_LD16_R_ABI_VERSION] = SKR_LINUX_DIRECT16_ABI_VERSION;
    words[SKR_LD16_R_WORD_COUNT] = SKR_LINUX_DIRECT16_REPORT_WORDS;
    words[SKR_LD16_R_PROFILE] = SKR_LINUX_DIRECT16_PROFILE;
    words[SKR_LD16_R_GENERATION] = SKR_LINUX_DIRECT16_GENERATION;
    words[SKR_LD16_R_STATUS] = 1;
    words[SKR_LD16_R_FLAGS] = SKR_LINUX_DIRECT16_REPORT_F_LAYOUT |
        SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE |
        SKR_LINUX_DIRECT16_REPORT_F_TARGET_3GIB |
        SKR_LINUX_DIRECT16_REPORT_F_REFERENCE_ONLY;
    words[SKR_LD16_R_DESCRIPTOR_COUNT] = 6;
    words[SKR_LD16_R_DESCRIPTOR_CRC32C] = UINT32_C(0x12345678);
    words[SKR_LD16_R_INPUT_CRC32C] = UINT32_C(0x90abcdef);
    words[SKR_LD16_R_TOTAL_USABLE_LO] = UINT32_C(0xc0000000);
    words[SKR_LD16_R_GUEST_END_LO] = UINT32_C(0xc0a00000);
    words[SKR_LD16_R_BOOT_REQUIRED_END_LO] = UINT32_C(0x04c00000);
    words[SKR_LD16_R_INITRD_ADDRESS] = UINT32_C(0xc09fc000);
    words[SKR_LD16_R_INITRD_BYTES] = INITRAMFS_BYTES;
    words[SKR_LD16_R_E820_COUNT] = 13;
    words[SKR_LD16_R_PD_COUNT] = SKR_LINUX_DIRECT16_PD_COUNT;
    words[SKR_LD16_R_LEASE_GENERATION_LO] = UINT32_C(0x55667788);
    words[SKR_LD16_R_LEASE_GENERATION_HI] = UINT32_C(0x11223344);
    for (unsigned index = 0; index < 8; ++index)
        words[SKR_LD16_R_LEASE_DIGEST + index] =
            UINT32_C(0x10203040) + index;
    words[SKR_LD16_R_STORAGE_GENERATION_LO] = 7;
    words[SKR_LD16_R_STACK_LEASE] = UINT32_C(0xf0000);
    words[SKR_LD16_R_STACK_USABLE] = UINT32_C(0xef000);
    words[SKR_LD16_R_STACK_HIGH_WATER] = UINT32_C(0x1234);
    words[SKR_LD16_R_STACK_GUARD_OK] = 1;
    words[SKR_LD16_R_RUNTIME_STATUS] = 1;
    words[SKR_LD16_R_PML4] = SKR_LINUX_DIRECT16_PML4;
    words[SKR_LD16_R_PDPT] = SKR_LINUX_DIRECT16_PDPT;
    words[SKR_LD16_R_PD0] = SKR_LINUX_DIRECT16_PD0;
    words[SKR_LD16_R_PD1] = SKR_LINUX_DIRECT16_PD1;
    words[SKR_LD16_R_PD2] = SKR_LINUX_DIRECT16_PD2;
    words[SKR_LD16_R_PD3] = SKR_LINUX_DIRECT16_PD3;
    words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO] = UINT32_C(0x80000000);
    words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_HI] = 1;
    return report;
}

static void expect_report_finalize_failure(SkrLinuxDirect16Report report) {
    const SkrLinuxDirect16Report before = report;
    assert(skr_linux_direct16_report_finalize(&report) ==
           SKR_LINUX_DIRECT16_INVALID_CONTRACT);
    assert(!memcmp(&report, &before, sizeof report));
}

static void verify_report_codec(void) {
    SkrLinuxDirect16Report report = make_report();
    assert(skr_linux_direct16_report_finalize(&report) ==
           SKR_LINUX_DIRECT16_OK);
    assert(report.words[SKR_LD16_R_CRC32C] == UINT32_C(0x8c1cd5ff));
    assert(skr_linux_direct16_report_valid(&report));
    uint8_t wire[SKR_LINUX_DIRECT16_REPORT_WORDS * sizeof(uint32_t)];
    memset(wire, 0xa5, sizeof wire);
    assert(skr_linux_direct16_report_encode(
               &report, wire, sizeof wire) == SKR_LINUX_DIRECT16_OK);
    assert(wire[0] == 'S' && wire[1] == 'K' && wire[2] == 'R' &&
           wire[3] == '6');
    SkrLinuxDirect16Report decoded;
    memset(&decoded, 0x5a, sizeof decoded);
    assert(skr_linux_direct16_report_decode(
               wire, sizeof wire, &decoded) == SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(&decoded, &report, sizeof report));
    assert(decoded.words[SKR_LD16_R_LEASE_GENERATION_LO] ==
           UINT32_C(0x55667788));
    assert(!memcmp(decoded.words + SKR_LD16_R_LEASE_DIGEST,
                   report.words + SKR_LD16_R_LEASE_DIGEST,
                   8 * sizeof(uint32_t)));

    SkrLinuxDirect16Report invalid = report;
    invalid.words[SKR_LD16_R_RESERVED_START] = 1;
    SkrLinuxDirect16Report before = invalid;
    assert(skr_linux_direct16_report_finalize(&invalid) ==
           SKR_LINUX_DIRECT16_INVALID_CONTRACT);
    assert(!memcmp(&invalid, &before, sizeof invalid));
    uint8_t unchanged[sizeof wire];
    uint8_t unchanged_before[sizeof wire];
    memset(unchanged, 0x3c, sizeof unchanged);
    memcpy(unchanged_before, unchanged, sizeof unchanged);
    assert(skr_linux_direct16_report_encode(
               &invalid, unchanged, sizeof unchanged) ==
           SKR_LINUX_DIRECT16_INVALID_CONTRACT);
    assert(!memcmp(unchanged, unchanged_before, sizeof unchanged));

    wire[17] ^= 1;
    memset(&decoded, 0xa5, sizeof decoded);
    before = decoded;
    assert(skr_linux_direct16_report_decode(
               wire, sizeof wire, &decoded) ==
           SKR_LINUX_DIRECT16_INVALID_CONTRACT);
    assert(!memcmp(&decoded, &before, sizeof decoded));

    invalid = make_report();
    invalid.words[SKR_LD16_R_TOTAL_USABLE_HI] = 1;
    expect_report_finalize_failure(invalid);
    invalid = make_report();
    invalid.words[SKR_LD16_R_GUEST_END_LO]++;
    expect_report_finalize_failure(invalid);
    invalid = make_report();
    invalid.words[SKR_LD16_R_INITRD_ADDRESS]++;
    expect_report_finalize_failure(invalid);
    invalid = make_report();
    invalid.words[SKR_LD16_R_INITRD_ADDRESS] = UINT32_C(0xc09ff000);
    invalid.words[SKR_LD16_R_INITRD_BYTES] = UINT32_C(0x2000);
    expect_report_finalize_failure(invalid);
    invalid = make_report();
    invalid.words[SKR_LD16_R_INITRD_ADDRESS] =
        SKR_LINUX_DIRECT16_KERNEL_BASE;
    expect_report_finalize_failure(invalid);
    invalid = make_report();
    invalid.words[SKR_LD16_R_INITRD_ADDRESS] = UINT32_C(0x000a0000);
    expect_report_finalize_failure(invalid);
    invalid = make_report();
    invalid.words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO] = 0;
    invalid.words[SKR_LD16_R_MAXIMUM_PHYSICAL_END_HI] = 0;
    expect_report_finalize_failure(invalid);
}

static void verify_round_trip(void) {
    SkrLinuxDirect16RamDescriptor descriptors[3];
    make_vector(descriptors);
    const SkrLinuxDirect16Inputs source = make_inputs(descriptors, 3);
    _Alignas(64) uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES];
    memset(mailbox, 0xa5, sizeof mailbox);
    assert(skr_linux_direct16_encode_inputs(
               RUNTIME_BASE, &source, mailbox, sizeof mailbox) ==
           SKR_LINUX_DIRECT16_OK);
    assert(skr_linux_direct16_load_le32(
               mailbox + word_byte(SKR_LD16_I_DESCRIPTOR_CRC32C)) ==
           UINT32_C(0x83f12739));
    assert(skr_linux_direct16_load_le32(
               mailbox + word_byte(SKR_LD16_I_INPUT_CRC32C)) ==
           UINT32_C(0x3fc46875));

    for (size_t index = 0;
         index < word_byte(SKR_LINUX_DIRECT16_INPUT_WORD); ++index)
        assert(mailbox[index] == 0xa5);
    assert(mailbox[word_byte(SKR_LD16_I_MAGIC) + 0] == 'L');
    assert(mailbox[word_byte(SKR_LD16_I_MAGIC) + 1] == 'D');
    assert(mailbox[word_byte(SKR_LD16_I_MAGIC) + 2] == '1');
    assert(mailbox[word_byte(SKR_LD16_I_MAGIC) + 3] == '6');
    assert(skr_linux_direct16_load_le32(
               mailbox + word_byte(SKR_LD16_I_ABI_VERSION)) == 2);
    assert(skr_linux_direct16_load_le32(
               mailbox + word_byte(SKR_LD16_I_PROFILE)) == 16);
    assert(skr_linux_direct16_load_le64(
               mailbox + word_byte(SKR_LD16_I_TOTAL_USABLE_LO)) ==
           UINT64_C(0x60000000));
    assert(skr_linux_direct16_load_le64(
               mailbox + word_byte(SKR_LD16_I_GUEST_END_LO)) ==
           UINT64_C(0x60400000));
    for (size_t index = 3 * SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES;
         index < SKR_LINUX_DIRECT16_DESCRIPTOR_TABLE_WORDS * 4; ++index)
        assert(mailbox[word_byte(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD) + index] ==
               0);
    assert(skr_linux_direct16_load_le32(
               mailbox + word_byte(SKR_LINUX_DIRECT16_STOP_WORD)) == 0);

    SkrLinuxDirect16Inputs decoded;
    SkrLinuxDirect16RamDescriptor decoded_descriptors[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    volatile uint8_t *stop = NULL;
    assert(skr_linux_direct16_decode_inputs(
               RUNTIME_BASE, mailbox, sizeof mailbox, &decoded,
               decoded_descriptors, &stop) == SKR_LINUX_DIRECT16_OK);
    assert(decoded.ram == decoded_descriptors && decoded.ram_count == 3);
    assert(!memcmp(decoded_descriptors, descriptors, sizeof descriptors));
    assert(decoded.kernel == source.kernel &&
           decoded.kernel_size == source.kernel_size &&
           decoded.kernel_reservation_size == source.kernel_reservation_size);
    assert(decoded.initramfs == source.initramfs &&
           decoded.initramfs_size == source.initramfs_size);
    assert(decoded.storage_service == source.storage_service &&
           decoded.storage_generation == source.storage_generation);
    assert(decoded.lease_generation == source.lease_generation);
    assert(!memcmp(decoded.lease_digest, source.lease_digest,
                   sizeof decoded.lease_digest));
    assert(stop == mailbox + word_byte(SKR_LINUX_DIRECT16_STOP_WORD));
    assert(skr_linux_direct16_write_stop_word(mailbox, sizeof mailbox) == stop);
    assert(skr_linux_direct16_load_le32(stop) ==
           SKR_LINUX_DIRECT16_STOP_VALUE);
}

static void expect_decode_failure(
    uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES]) {
    SkrLinuxDirect16Inputs output;
    SkrLinuxDirect16Inputs before_output;
    SkrLinuxDirect16RamDescriptor descriptors[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    SkrLinuxDirect16RamDescriptor before_descriptors[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    memset(&output, 0xa5, sizeof output);
    memset(descriptors, 0x5a, sizeof descriptors);
    memcpy(&before_output, &output, sizeof output);
    memcpy(before_descriptors, descriptors, sizeof descriptors);
    volatile uint8_t *stop = (volatile uint8_t *)(uintptr_t)UINT64_C(0x1234);
    assert(skr_linux_direct16_decode_inputs(
               RUNTIME_BASE, mailbox, SKR_LINUX_DIRECT16_MAILBOX_BYTES,
               &output, descriptors, &stop) != SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(&output, &before_output, sizeof output));
    assert(!memcmp(descriptors, before_descriptors, sizeof descriptors));
    assert(stop == (volatile uint8_t *)(uintptr_t)UINT64_C(0x1234));
}

static void verify_decode_refusals(void) {
    SkrLinuxDirect16RamDescriptor descriptors[3];
    make_vector(descriptors);
    const SkrLinuxDirect16Inputs inputs = make_inputs(descriptors, 3);
    _Alignas(64) uint8_t valid[SKR_LINUX_DIRECT16_MAILBOX_BYTES] = {0};
    assert(skr_linux_direct16_encode_inputs(
               RUNTIME_BASE, &inputs, valid, sizeof valid) ==
           SKR_LINUX_DIRECT16_OK);

    static const unsigned scalar_words[] = {
        SKR_LD16_I_MAGIC, SKR_LD16_I_ABI_VERSION,
        SKR_LD16_I_HEADER_WORDS, SKR_LD16_I_PROFILE,
        SKR_LD16_I_GENERATION, SKR_LD16_I_FLAGS,
        SKR_LD16_I_DESCRIPTOR_STRIDE, SKR_LD16_I_RESERVED_205,
        SKR_LD16_I_RESERVED_206, SKR_LD16_I_RESERVED_207
    };
    for (size_t index = 0;
         index < sizeof scalar_words / sizeof scalar_words[0]; ++index) {
        uint8_t mutated[sizeof valid];
        memcpy(mutated, valid, sizeof mutated);
        const uint32_t old = skr_linux_direct16_load_le32(
            mutated + word_byte(scalar_words[index]));
        skr_linux_direct16_store_le32(
            mutated + word_byte(scalar_words[index]), old ^ UINT32_C(1));
        recompute_input_crc(mutated);
        expect_decode_failure(mutated);
    }

    uint8_t mutated[sizeof valid];
    memcpy(mutated, valid, sizeof mutated);
    mutated[word_byte(SKR_LD16_I_INPUT_CRC32C)] ^= 1;
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    mutated[word_byte(SKR_LD16_I_LEASE_DIGEST) + 1] ^= 1;
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    skr_linux_direct16_store_le32(
        mutated + word_byte(SKR_LD16_I_DESCRIPTOR_COUNT), 0);
    recompute_input_crc(mutated);
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    skr_linux_direct16_store_le32(
        mutated + word_byte(SKR_LD16_I_DESCRIPTOR_COUNT), 17);
    recompute_input_crc(mutated);
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    mutated[word_byte(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD) + 1] ^= 1;
    recompute_input_crc(mutated);
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    mutated[word_byte(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD) +
            3 * SKR_LINUX_DIRECT16_DESCRIPTOR_BYTES] = 1;
    recompute_input_crc(mutated);
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    skr_linux_direct16_store_le64(
        mutated + word_byte(SKR_LINUX_DIRECT16_DESCRIPTOR_WORD),
        SKR_LINUX_DIRECT16_ALIGNMENT);
    recompute_descriptor_and_input_crc(mutated);
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    skr_linux_direct16_store_le64(
        mutated + word_byte(SKR_LD16_I_TOTAL_USABLE_LO),
        UINT64_C(0x60000001));
    recompute_input_crc(mutated);
    expect_decode_failure(mutated);

    memcpy(mutated, valid, sizeof mutated);
    skr_linux_direct16_store_le64(
        mutated + word_byte(SKR_LD16_I_STOP_POINTER_LO),
        RUNTIME_BASE + SKR_LINUX_DIRECT16_MAILBOX_OFFSET);
    recompute_input_crc(mutated);
    expect_decode_failure(mutated);
}

static void expect_encode_failure(const SkrLinuxDirect16Inputs *inputs) {
    uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES];
    uint8_t before[sizeof mailbox];
    memset(mailbox, 0x3c, sizeof mailbox);
    memcpy(before, mailbox, sizeof before);
    assert(skr_linux_direct16_encode_inputs(
               RUNTIME_BASE, inputs, mailbox, sizeof mailbox) !=
           SKR_LINUX_DIRECT16_OK);
    assert(!memcmp(mailbox, before, sizeof mailbox));
}

static void verify_encode_refusals(void) {
    SkrLinuxDirect16RamDescriptor descriptors[3];
    make_vector(descriptors);
    SkrLinuxDirect16Inputs inputs = make_inputs(descriptors, 3);

    inputs.ram_count = 0;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.generation = 2;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.lease_generation = 0;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.flags = 1;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    memset(inputs.lease_digest, 0, sizeof inputs.lease_digest);
    expect_encode_failure(&inputs);

    inputs = make_inputs(descriptors, 3);
    inputs.kernel = (const uint8_t *)(uintptr_t)RUNTIME_BASE;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.storage_generation = 0;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.kernel = (const uint8_t *)((uintptr_t)inputs.kernel + 1u);
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.kernel_reservation_size--;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.initramfs = (const uint8_t *)((uintptr_t)inputs.initramfs + 1u);
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.initramfs_reservation_size--;
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.storage_service = (const volatile uint8_t *)
        ((uintptr_t)inputs.storage_service + 1u);
    expect_encode_failure(&inputs);
    inputs = make_inputs(descriptors, 3);
    inputs.storage_service_reservation_size--;
    expect_encode_failure(&inputs);

    inputs = make_inputs(descriptors, 3);
    descriptors[1].guest_base = descriptors[0].bytes;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[1].guest_base++;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[1].backing_physical = descriptors[0].backing_physical +
        SKR_LINUX_DIRECT16_ALIGNMENT;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[1].backing_physical++;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[1].flags = 1;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[1].reserved = 1;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[1].bytes--;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[1].bytes = 0;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[2].bytes = SKR_LINUX_DIRECT16_ALIGNMENT;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[2].guest_base = UINT64_C(0xe0000000);
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[2].guest_base = UINT64_C(0x100000000);
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[2].backing_physical =
        UINT64_MAX & ~(UINT64_C(0x200000) - 1u);
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[0].backing_physical = RUNTIME_BASE;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[0].backing_physical = KERNEL_POINTER;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[0].backing_physical = INITRAMFS_POINTER;
    expect_encode_failure(&inputs);
    make_vector(descriptors);
    inputs = make_inputs(descriptors, 3);
    descriptors[0].backing_physical = STORAGE_POINTER;
    expect_encode_failure(&inputs);
}

static void verify_sixteen_descriptors(void) {
    SkrLinuxDirect16RamDescriptor descriptors[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    const uint64_t bytes = UINT64_C(0x06000000);
    uint64_t guest = 0;
    uint64_t physical = UINT64_C(0x100000000);
    for (size_t index = 0; index < SKR_LINUX_DIRECT16_MAX_DESCRIPTORS;
         ++index) {
        descriptors[index] = (SkrLinuxDirect16RamDescriptor) {
            .guest_base = guest,
            .backing_physical = physical,
            .bytes = bytes
        };
        guest += bytes + SKR_LINUX_DIRECT16_ALIGNMENT;
        physical += bytes;
    }
    SkrLinuxDirect16Inputs inputs = make_inputs(
        descriptors, SKR_LINUX_DIRECT16_MAX_DESCRIPTORS);
    uint8_t mailbox[SKR_LINUX_DIRECT16_MAILBOX_BYTES] = {0};
    assert(skr_linux_direct16_encode_inputs(
               RUNTIME_BASE, &inputs, mailbox, sizeof mailbox) ==
           SKR_LINUX_DIRECT16_OK);
    SkrLinuxDirect16Inputs decoded;
    SkrLinuxDirect16RamDescriptor decoded_descriptors[
        SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    volatile uint8_t *stop;
    assert(skr_linux_direct16_decode_inputs(
               RUNTIME_BASE, mailbox, sizeof mailbox, &decoded,
               decoded_descriptors, &stop) == SKR_LINUX_DIRECT16_OK);
    assert(decoded.ram_count == SKR_LINUX_DIRECT16_MAX_DESCRIPTORS);
    assert(!memcmp(descriptors, decoded_descriptors, sizeof descriptors));
}

int main(void) {
    assert(sizeof(SkrLinuxDirect16RamDescriptor) == 32);
    verify_codec_and_crc();
    verify_report_codec();
    verify_round_trip();
    verify_decode_refusals();
    verify_encode_refusals();
    verify_sixteen_descriptors();
    puts("profile16 ABI2 little-endian codec, CRC and immutable refusal: PASS");
    return 0;
}
