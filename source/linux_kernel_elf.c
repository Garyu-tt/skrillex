/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_kernel_elf.h"
#include <string.h>

/* Linux v6.8 arch/x86/boot/compressed/misc.c:parse_elf and
 * arch/x86/kernel/head_64.S:startup_64 define the physical load/entry contract.
 * This deliberately supports the original fixed-address, no-relocation case. */
static uint16_t le16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | (uint16_t)p[1] << 8);
}
static uint32_t le32(const uint8_t *p) {
    return (uint32_t)le16(p) | (uint32_t)le16(p + 2) << 16;
}
static uint64_t le64(const uint8_t *p) {
    return (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
}
static int within(uint64_t offset, uint64_t length, uint64_t size) {
    return offset <= size && length <= size - offset;
}
static int overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return n && m && (a <= b ? b - a < n : a - b < m);
}

SkrLinuxKernelElfStatus skr_linux_kernel_elf_inspect(
    const uint8_t *file, size_t file_size, uint64_t base,
    uint64_t size, SkrLinuxKernelElf *out) {
    if (!file || !out || !size) return SKR_LINUX_KERNEL_ELF_INVALID_ARGUMENT;
    if (overlap((uintptr_t)out, sizeof *out, (uintptr_t)file, file_size))
        return SKR_LINUX_KERNEL_ELF_ALIAS;
    if (file_size < 64 || file_size > SKR_LINUX_KERNEL_ELF_MAX_BYTES ||
        size > SKR_LINUX_KERNEL_ELF_MAX_BYTES || base < UINT64_C(0x200000) ||
        base % UINT64_C(0x200000) || base >= UINT64_C(0x100000000) ||
        size > UINT64_C(0x100000000) - base)
        return SKR_LINUX_KERNEL_ELF_UNSUPPORTED;
    if (memcmp(file, "\177ELF", 4) || file[4] != 2 || file[5] != 1 ||
        file[6] != 1 || (file[7] != 0 && file[7] != 3) || file[8] ||
        le16(file + 16) != 2 || le16(file + 18) != 62 || le32(file + 20) != 1 ||
        le32(file + 48) || le16(file + 52) != 64 || le16(file + 54) != 56)
        return SKR_LINUX_KERNEL_ELF_INVALID_FORMAT;
    const uint64_t table = le64(file + 32);
    const unsigned count = le16(file + 56);
    if (!count || count > SKR_LINUX_KERNEL_ELF_MAX_HEADERS || table < 64 ||
        !within(table, (uint64_t)count * 56, file_size))
        return SKR_LINUX_KERNEL_ELF_INVALID_FORMAT;
    SkrLinuxKernelElf plan = {.entry = le64(file + 24)};
    uint64_t lowest = UINT64_MAX;
    unsigned entry_matches = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *p = file + (size_t)table + i * 56;
        const uint32_t type = le32(p), flags = le32(p + 4);
        const uint64_t offset = le64(p + 8), virtual_address = le64(p + 16);
        const uint64_t physical = le64(p + 24), bytes = le64(p + 32);
        const uint64_t memory = le64(p + 40), alignment = le64(p + 48);
        if (type == 0) continue;
        if (type == 4) {
            if (!within(offset, bytes, file_size))
                return SKR_LINUX_KERNEL_ELF_INVALID_FORMAT;
            continue;
        }
        if (type != 1 || plan.load_count == SKR_LINUX_KERNEL_ELF_MAX_LOADS)
            return SKR_LINUX_KERNEL_ELF_UNSUPPORTED;
        if (!(flags & 4) || (flags & ~7u) || !memory || bytes > memory ||
            !within(offset, bytes, file_size) || memory > UINT64_MAX - virtual_address ||
            physical < base ||
            !within(physical - base, memory, size) ||
            alignment < UINT64_C(0x200000) || (alignment & (alignment - 1)) ||
            ((offset ^ virtual_address) & (alignment - 1)))
            return SKR_LINUX_KERNEL_ELF_INVALID_FORMAT;
        for (size_t j = 0; j < plan.load_count; ++j) {
            const SkrLinuxKernelElfLoad *q = &plan.loads[j];
            if (overlap(physical, memory, q->physical_address, q->memory_size) ||
                overlap(offset, bytes, q->file_offset, q->file_size))
                return SKR_LINUX_KERNEL_ELF_INVALID_FORMAT;
        }
        if (physical < lowest) lowest = physical;
        if ((flags & 1) && plan.entry >= physical &&
            plan.entry - physical < bytes)
            ++entry_matches;
        plan.loads[plan.load_count++] = (SkrLinuxKernelElfLoad){
            .physical_address = physical, .file_offset = offset,
            .file_size = bytes, .memory_size = memory, .flags = flags
        };
    }
    if (!plan.load_count || lowest != base || entry_matches != 1)
        return SKR_LINUX_KERNEL_ELF_INVALID_FORMAT;
    *out = plan;
    return SKR_LINUX_KERNEL_ELF_OK;
}

SkrLinuxKernelElfStatus skr_linux_kernel_elf_install(
    SkrMachine *machine, const uint8_t *file, size_t file_size,
    uint64_t base, uint64_t size, SkrLinuxKernelElf *out) {
    if (!machine || !out) return SKR_LINUX_KERNEL_ELF_INVALID_ARGUMENT;
    if (overlap((uintptr_t)out, sizeof *out, (uintptr_t)file, file_size) ||
        overlap((uintptr_t)out, sizeof *out, (uintptr_t)machine, sizeof *machine))
        return SKR_LINUX_KERNEL_ELF_ALIAS;
    SkrLinuxKernelElf plan;
    SkrLinuxKernelElfStatus status = skr_linux_kernel_elf_inspect(
        file, file_size, base, size, &plan);
    if (status != SKR_LINUX_KERNEL_ELF_OK) return status;
    const uint8_t *view = NULL;
    if (skr_machine_ram_span(machine, base, (size_t)size,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE,
            &view) != SKR_MACHINE_OK)
        return SKR_LINUX_KERNEL_ELF_NO_RAM;
    if (overlap((uintptr_t)view, size, (uintptr_t)file, file_size) ||
        overlap((uintptr_t)view, size, (uintptr_t)out, sizeof *out) ||
        overlap((uintptr_t)view, size, (uintptr_t)machine, sizeof *machine))
        return SKR_LINUX_KERNEL_ELF_ALIAS;
    uint8_t *destination = (uint8_t *)view;
    memset(destination, 0, (size_t)size);
    for (size_t i = 0; i < plan.load_count; ++i) {
        const SkrLinuxKernelElfLoad *s = &plan.loads[i];
        memcpy(destination + (size_t)(s->physical_address - base),
               file + (size_t)s->file_offset, (size_t)s->file_size);
    }
    *out = plan;
    return SKR_LINUX_KERNEL_ELF_OK;
}

const char *skr_linux_kernel_elf_status_name(SkrLinuxKernelElfStatus status) {
    switch (status) {
    case SKR_LINUX_KERNEL_ELF_OK: return "ok";
    case SKR_LINUX_KERNEL_ELF_INVALID_ARGUMENT: return "invalid argument";
    case SKR_LINUX_KERNEL_ELF_INVALID_FORMAT: return "invalid kernel ELF";
    case SKR_LINUX_KERNEL_ELF_UNSUPPORTED: return "unsupported kernel ELF";
    case SKR_LINUX_KERNEL_ELF_NO_RAM: return "kernel reservation is not writable executable RAM";
    case SKR_LINUX_KERNEL_ELF_ALIAS: return "kernel destination aliases loader inputs";
    }
    return "unknown kernel ELF status";
}
