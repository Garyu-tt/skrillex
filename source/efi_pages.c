/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/efi_pages.h"
#include <string.h>

#define EFI_ERROR(n) (UINT64_C(0x8000000000000000) | (n))
enum { INVALID = 2, UNSUPPORTED = 3, SHORT_BUFFER = 5, NO_RESOURCES = 9, NOT_FOUND = 14 };
enum { LOADER_CODE = 1, LOADER_DATA = 2, CONVENTIONAL = 7, DESCRIPTOR_BYTES = 40 };

SkrMachineStatus skr_efi_pages_map(SkrEfiPages *pages, SkrMachine *machine,
                                   uint64_t base, uint8_t *ram, unsigned count) {
    if (!pages || pages->count || !count || count > SKR_EFI_MAX_PAGES ||
        base % SKR_EFI_PAGE_BYTES) return SKR_MACHINE_INVALID_ARGUMENT;
    SkrMachineStatus rc = skr_machine_map_ram(machine, base, ram, count * SKR_EFI_PAGE_BYTES,
                                               SKR_MACHINE_READ | SKR_MACHINE_WRITE);
    if (rc == SKR_MACHINE_OK) *pages = (SkrEfiPages){.machine = machine, .base = base, .count = count, .key = 1};
    return rc;
}

static uint8_t *writable(const SkrMachine *machine, uint64_t address, size_t size) {
    uint8_t *p;
    return address && skr_machine_ram_write_span(machine, address, size, &p) == SKR_MACHINE_OK ? p : NULL;
}

static void store_le(uint8_t *dst, unsigned width, uint64_t value) {
    for (unsigned i = 0; i < width; ++i) dst[i] = (uint8_t)(value >> (8 * i));
}

enum { PAGE_OWNER = 1, POOL_OWNER = 2, CODE_OWNER = 3 };

static uint64_t reserve_pages(SkrEfiPages *pages, uint64_t count, uint64_t maximum,
                              unsigned owner, uint8_t *dst) {
    unsigned available = 0;
    for (unsigned i = 0; i < pages->count; ++i) {
        uint64_t last_byte = pages->base + (i + 1u) * SKR_EFI_PAGE_BYTES - 1u;
        if (last_byte > maximum) break;
        available = pages->allocated[i] ? 0 : available + 1;
        if (available == count) {
            unsigned first = i + 1 - available;
            memset(pages->allocated + first, owner, available);
            store_le(dst, 8, pages->base + first * SKR_EFI_PAGE_BYTES);
            ++pages->key;
            return 0;
        }
    }
    return EFI_ERROR(NO_RESOURCES);
}

uint64_t skr_efi_allocate_pages(SkrEfiPages *pages,
                                uint64_t mode, uint64_t type, uint64_t count, uint64_t output) {
    if (!pages || !pages->count || !count) return EFI_ERROR(INVALID);
    if (mode == 2 && type == LOADER_CODE) {
        uint64_t address;
        if (!writable(pages->machine, output, 8) ||
            skr_machine_read_le(pages->machine, output, 8, &address) ||
            address % SKR_EFI_PAGE_BYTES) return EFI_ERROR(INVALID);
        if (address < pages->base) return EFI_ERROR(NOT_FOUND);
        uint64_t first = (address - pages->base) / SKR_EFI_PAGE_BYTES;
        if (first >= pages->count || count > pages->count - first) return EFI_ERROR(NOT_FOUND);
        for (uint64_t i = first; i < first + count; ++i)
            if (pages->allocated[i]) return EFI_ERROR(NOT_FOUND);
        memset(pages->allocated + first, CODE_OWNER, (size_t)count);
        ++pages->key;
        return 0;
    }
    if (mode > 1 || type != LOADER_DATA) return EFI_ERROR(UNSUPPORTED);
    uint8_t *dst = writable(pages->machine, output, 8);
    if (!dst) return EFI_ERROR(INVALID);
    uint64_t maximum = UINT64_MAX;
    if (mode == 1 && skr_machine_read_le(pages->machine, output, 8, &maximum) != SKR_MACHINE_OK)
        return EFI_ERROR(INVALID);
    return reserve_pages(pages,count,maximum,PAGE_OWNER,dst);
}

/* One dedicated mapped page per small pool buffer. Its base is the sole
 * valid FreePool token until it is released. */
static uint64_t allocate_pool(SkrEfiPages *pages, uint64_t type, uint64_t size, uint64_t output) {
    uint8_t *dst = writable(pages->machine,output,8);
    if (!dst) return EFI_ERROR(INVALID);
    if (type != LOADER_DATA) return EFI_ERROR(UNSUPPORTED);
    if (size > SKR_EFI_PAGE_BYTES) return EFI_ERROR(NO_RESOURCES);
    return reserve_pages(pages,1,UINT64_MAX,POOL_OWNER,dst);
}

static uint64_t free_pool(SkrEfiPages *pages, uint64_t address) {
    if (!address || address < pages->base || address % SKR_EFI_PAGE_BYTES)
        return EFI_ERROR(INVALID);
    uint64_t index = (address - pages->base) / SKR_EFI_PAGE_BYTES;
    if (index >= pages->count || pages->allocated[index] != POOL_OWNER)
        return EFI_ERROR(INVALID);
    pages->allocated[index] = 0;
    ++pages->key;
    return 0;
}

uint64_t skr_efi_free_pages(SkrEfiPages *pages, uint64_t address, uint64_t count) {
    if (!pages || !pages->count || !count || address % SKR_EFI_PAGE_BYTES)
        return EFI_ERROR(INVALID);
    if (address < pages->base) return EFI_ERROR(NOT_FOUND);
    uint64_t first = (address - pages->base) / SKR_EFI_PAGE_BYTES;
    if (first >= pages->count || count > pages->count - first) return EFI_ERROR(NOT_FOUND);
    for (unsigned i = 0; i < count; ++i)
        if (pages->allocated[first + i] != PAGE_OWNER && pages->allocated[first + i] != CODE_OWNER) return EFI_ERROR(NOT_FOUND);
    memset(pages->allocated + first, 0, (size_t)count);
    ++pages->key;
    return 0;
}

/* The spans are individually valid, but overlapping outputs cannot hold
 * independent results. Compare offsets without forming an overflowing end. */
static int overlap(uint64_t a, size_t an, uint64_t b, size_t bn) {
    return a <= b ? b-a < an : a-b < bn;
}

uint64_t skr_efi_get_memory_map(const SkrEfiPages *pages,
                                uint64_t size, uint64_t map, uint64_t key,
                                uint64_t stride, uint64_t version) {
    if (!pages || !pages->count) return EFI_ERROR(INVALID);
    const SkrMachine *machine = pages->machine;
    uint64_t capacity;
    uint8_t *size_out = writable(machine, size, 8);
    if (!size_out ||
        skr_machine_read_le(machine, size, 8, &capacity) != SKR_MACHINE_OK) return EFI_ERROR(INVALID);
    size_t used = DESCRIPTOR_BYTES;
    for (unsigned i = 1; i < pages->count; ++i)
        if (pages->allocated[i] != pages->allocated[i-1]) used += DESCRIPTOR_BYTES;
    if (capacity < used) {
        store_le(size_out, 8, used);
        return EFI_ERROR(SHORT_BUFFER);
    }
    uint8_t *dst = writable(machine, map, used), *key_out = writable(machine, key, 8);
    uint8_t *stride_out = writable(machine, stride, 8), *version_out = writable(machine, version, 4);
    if (!dst || !key_out || !stride_out || !version_out) return EFI_ERROR(INVALID);
    const uint64_t addresses[] = {size, map, key, stride, version};
    const size_t lengths[] = {8, used, 8, 8, 4};
    for (unsigned i = 0; i < 5; ++i)
        for (unsigned j = i+1; j < 5; ++j)
            if (overlap(addresses[i], lengths[i], addresses[j], lengths[j]))
                return EFI_ERROR(INVALID);
    memset(dst,0,used);
    used = 0;
    for (unsigned first = 0; first < pages->count;) {
        unsigned end = first + 1;
        while (end < pages->count && pages->allocated[end] == pages->allocated[first]) ++end;
        uint8_t *d = dst + used;
        unsigned type = pages->allocated[first] ? LOADER_DATA : CONVENTIONAL;
        if (pages->allocated[first] == CODE_OWNER) type = LOADER_CODE;
        store_le(d, 4, type);
        store_le(d + 8, 8, pages->base + first * SKR_EFI_PAGE_BYTES);
        store_le(d + 24, 8, end - first);
        used += DESCRIPTOR_BYTES;
        first = end;
    }
    store_le(size_out, 8, used);
    store_le(key_out, 8, pages->key);
    store_le(stride_out, 8, DESCRIPTOR_BYTES);
    store_le(version_out, 4, 1);
    return 0;
}

uint64_t skr_efi_call_page_service(SkrEfiPages *pages, unsigned slot,
                                   const uint64_t registers[16]) {
    if (!pages || !pages->count || !registers) return EFI_ERROR(INVALID);
    switch (slot) {
    case SKR_EFI_ALLOCATE_PAGES_SLOT:
        return skr_efi_allocate_pages(pages, registers[1], registers[2], registers[8], registers[9]);
    case SKR_EFI_FREE_PAGES_SLOT:
        return skr_efi_free_pages(pages, registers[1], registers[2]);
    case SKR_EFI_ALLOCATE_POOL_SLOT:
        return allocate_pool(pages,registers[1],registers[2],registers[8]);
    case SKR_EFI_FREE_POOL_SLOT:
        return free_pool(pages,registers[1]);
    case SKR_EFI_GET_MEMORY_MAP_SLOT: {
        /* Return address plus four home slots precede argument five. */
        const uint8_t *arg;
        if (registers[4] > UINT64_MAX - 40 ||
            skr_machine_ram_span(pages->machine, registers[4] + 40, 8, SKR_MACHINE_READ,
                                 &arg) != SKR_MACHINE_OK) return EFI_ERROR(INVALID);
        uint64_t version = 0;
        for (unsigned i = 0; i < 8; ++i) version |= (uint64_t)arg[i] << (8 * i);
        return skr_efi_get_memory_map(pages, registers[1], registers[2], registers[8],
                                      registers[9], version);
    }
    default: return EFI_ERROR(UNSUPPORTED);
    }
}
