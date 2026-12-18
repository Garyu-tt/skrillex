/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_KERNEL_ELF_H
#define SKRILLEX_LINUX_KERNEL_ELF_H

#include "skrillex/machine.h"
#include <stddef.h>
#include <stdint.h>

enum {
    SKR_LINUX_KERNEL_ELF_MAX_BYTES = 128 * 1024 * 1024,
    SKR_LINUX_KERNEL_ELF_MAX_LOADS = 16,
    SKR_LINUX_KERNEL_ELF_MAX_HEADERS = 32
};

typedef enum SkrLinuxKernelElfStatus {
    SKR_LINUX_KERNEL_ELF_OK = 0,
    SKR_LINUX_KERNEL_ELF_INVALID_ARGUMENT,
    SKR_LINUX_KERNEL_ELF_INVALID_FORMAT,
    SKR_LINUX_KERNEL_ELF_UNSUPPORTED,
    SKR_LINUX_KERNEL_ELF_NO_RAM,
    SKR_LINUX_KERNEL_ELF_ALIAS
} SkrLinuxKernelElfStatus;

typedef struct SkrLinuxKernelElfLoad {
    uint64_t physical_address;
    uint64_t file_offset;
    uint64_t file_size;
    uint64_t memory_size;
    uint32_t flags;
} SkrLinuxKernelElfLoad;

typedef struct SkrLinuxKernelElf {
    uint64_t entry;
    size_t load_count;
    SkrLinuxKernelElfLoad loads[SKR_LINUX_KERNEL_ELF_MAX_LOADS];
} SkrLinuxKernelElf;

/* Fixed-address Linux x86-64 kernel ELF, not the Application Mode ELF loader.
 * Inspect original ET_EXEC bytes; use p_paddr and the physical e_entry exactly,
 * without guessing an offset, translating a virtual entry, or applying relocs.
 * The caller supplies the original bzImage preferred_address and init_size.
 * Every load must fit this bounded low physical reservation; the lowest load
 * must start at preferred_address and entry must name initialized executable
 * bytes. PT_LOAD, PT_NOTE and PT_NULL only. Failure leaves out unchanged.
 * Identity mapping, boot_params/RSI, GDT and long mode remain caller duties. */
SkrLinuxKernelElfStatus skr_linux_kernel_elf_inspect(
    const uint8_t *file, size_t file_size, uint64_t preferred_address,
    uint64_t reservation_size, SkrLinuxKernelElf *out);

/* Validate all file ranges and one writable/executable RAM reservation before
 * touching guest memory. Reject host backing aliases with file/out. Zero the
 * reservation (including BSS/gaps), then copy every original PT_LOAD byte.
 * The machine must be paused and the source immutable throughout this call.
 * No allocation, MMIO callback, guest-code modification or CPU transition. */
SkrLinuxKernelElfStatus skr_linux_kernel_elf_install(
    SkrMachine *machine, const uint8_t *file, size_t file_size,
    uint64_t preferred_address, uint64_t reservation_size,
    SkrLinuxKernelElf *out);

const char *skr_linux_kernel_elf_status_name(SkrLinuxKernelElfStatus status);

#endif
