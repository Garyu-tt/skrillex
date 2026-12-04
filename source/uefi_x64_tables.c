/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_x64_tables.h"

#include <stddef.h>
#include <string.h>

#define GUEST_LOW_LIMIT (UINT64_C(1) << 47)

static void put(uint8_t *out, unsigned width, uint64_t value) {
    for (unsigned byte = 0; byte < width; ++byte) {
        out[byte] = (uint8_t)value;
        value >>= 8;
    }
}

static uint32_t crc32(const uint8_t *bytes, size_t count) {
    uint32_t state = UINT32_MAX;
    for (size_t byte = 0; byte < count; ++byte) {
        state ^= bytes[byte];
        for (unsigned bit = 0; bit < 8; ++bit)
            state = (state >> 1) ^ ((state & 1u) ? UINT32_C(0xedb88320) : 0u);
    }
    return ~state;
}

static void header(uint8_t *table, uint64_t signature, uint32_t bytes) {
    put(table, 8, signature);
    put(table + 8, 4, SKR_UEFI_X64_REVISION_2_0);
    put(table + 12, 4, bytes);
    /* CRC32 and Reserved were initialized to zero. */
    put(table + 16, 4, crc32(table, bytes));
}

static int span(uint64_t address, uint64_t bytes, unsigned align) {
    return address && address < GUEST_LOW_LIMIT && !(address & (align - 1)) &&
           bytes <= GUEST_LOW_LIMIT - address;
}

static int console(uint64_t handle, uint64_t protocol) {
    return (!handle && !protocol) || (span(handle, 1, 1) && span(protocol, 8, 8));
}

int skr_uefi_x64_system_table(const SkrUefiX64SystemPointers *p,
                              uint8_t out[SKR_UEFI_X64_SYSTEM_BYTES]) {
    if (!p || !out || !span(p->vendor, 2, 2) ||
        !console(p->con_in_handle, p->con_in) ||
        !console(p->con_out_handle, p->con_out) ||
        !console(p->stderr_handle, p->stderr_protocol) ||
        !span(p->runtime_services, SKR_UEFI_X64_HEADER_BYTES, 8) ||
        !span(p->boot_services, SKR_UEFI_X64_BOOT_BYTES, 8) ||
        ((!p->config_count) != (!p->config_table)) ||
        p->config_count > GUEST_LOW_LIMIT / SKR_UEFI_X64_CONFIG_ENTRY_BYTES ||
        (p->config_count && !span(p->config_table,
          p->config_count * SKR_UEFI_X64_CONFIG_ENTRY_BYTES, 8)))
        return 0;

    uint8_t table[SKR_UEFI_X64_SYSTEM_BYTES] = {0};
    put(table + 24, 8, p->vendor);
    put(table + 32, 4, p->firmware_revision);
    put(table + 40, 8, p->con_in_handle);
    put(table + 48, 8, p->con_in);
    put(table + 56, 8, p->con_out_handle);
    put(table + 64, 8, p->con_out);
    put(table + 72, 8, p->stderr_handle);
    put(table + 80, 8, p->stderr_protocol);
    put(table + 88, 8, p->runtime_services);
    put(table + 96, 8, p->boot_services);
    put(table + 104, 8, p->config_count);
    put(table + 112, 8, p->config_table);
    header(table, SKR_UEFI_X64_SYSTEM_SIGNATURE, sizeof table);
    memcpy(out, table, sizeof table);
    return 1;
}

int skr_uefi_x64_boot_table(const uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT],
                            uint8_t out[SKR_UEFI_X64_BOOT_BYTES]) {
    if (!slots || !out) return 0;
    uint8_t table[SKR_UEFI_X64_BOOT_BYTES] = {0};
    for (unsigned i = 0; i < SKR_UEFI_X64_BOOT_SLOT_COUNT; ++i) {
        if (i == SKR_UEFI_X64_BS_RESERVED ? slots[i] != 0 : !span(slots[i], 1, 1))
            return 0;
        put(table + SKR_UEFI_X64_HEADER_BYTES + 8 * i, 8, slots[i]);
    }
    header(table, SKR_UEFI_X64_BOOT_SIGNATURE, sizeof table);
    memcpy(out, table, sizeof table);
    return 1;
}

int skr_uefi_x64_runtime_table(const uint64_t slots[SKR_UEFI_X64_RUNTIME_SLOT_COUNT],
                               uint8_t out[SKR_UEFI_X64_RUNTIME_BYTES]) {
    if (!slots || !out) return 0;
    uint8_t table[SKR_UEFI_X64_RUNTIME_BYTES] = {0};
    for (unsigned i = 0; i < SKR_UEFI_X64_RUNTIME_SLOT_COUNT; ++i) {
        if (!span(slots[i], 1, 1)) return 0;
        put(table + SKR_UEFI_X64_HEADER_BYTES + 8 * i, 8, slots[i]);
    }
    header(table, SKR_UEFI_X64_RUNTIME_SIGNATURE, sizeof table);
    memcpy(out, table, sizeof table);
    return 1;
}

const uint8_t skr_uefi_x64_loaded_image_guid[16] = {
    0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b
};

int skr_uefi_x64_loaded_image(uint64_t system_table, uint64_t image_base,
                              uint64_t image_size,
                              uint8_t out[SKR_UEFI_X64_LOADED_IMAGE_BYTES]) {
    if (!out || !span(system_table, SKR_UEFI_X64_SYSTEM_BYTES, 8) ||
        !image_size || !span(image_base, image_size, 4096)) return 0;
    uint8_t table[SKR_UEFI_X64_LOADED_IMAGE_BYTES] = {0};
    put(table, 4, 0x1000);
    put(table + 16, 8, system_table);
    put(table + 64, 8, image_base);
    put(table + 72, 8, image_size);
    put(table + 80, 4, 1); /* EfiLoaderCode */
    put(table + 84, 4, 2); /* EfiLoaderData */
    memcpy(out, table, sizeof table);
    return 1;
}

int skr_uefi_x64_prepare_entry(uint64_t image_handle, uint64_t system_table,
                                uint64_t stack_top, uint64_t return_pc,
                                SkrUefiX64Entry *out) {
    if (!out || !span(image_handle, 1, 1) ||
        !span(system_table, SKR_UEFI_X64_SYSTEM_BYTES, 8) ||
        !span(return_pc, 1, 1) || stack_top <= SKR_UEFI_X64_ENTRY_STACK_BYTES ||
        stack_top > GUEST_LOW_LIMIT || (stack_top & 15u))
        return 0;
    SkrUefiX64Entry entry = {0};
    entry.registers[1] = image_handle;
    entry.registers[2] = system_table;
    entry.registers[4] = stack_top - SKR_UEFI_X64_ENTRY_STACK_BYTES;
    put(entry.stack, 8, return_pc);
    *out = entry;
    return 1;
}
