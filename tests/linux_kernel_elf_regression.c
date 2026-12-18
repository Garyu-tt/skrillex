/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/linux_kernel_elf.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MIB = 1024 * 1024, BASE = 16 * MIB, RESERVE = 8 * MIB,
       FILE_BYTES = 8 * MIB + 128, RWX = 7 };
static void put16(uint8_t *p, uint16_t n) {
    p[0] = (uint8_t)n; p[1] = (uint8_t)(n >> 8);
}
static void put32(uint8_t *p, uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(n >> (i * 8));
}
static void put64(uint8_t *p, uint64_t n) {
    for (unsigned i = 0; i < 8; ++i) p[i] = (uint8_t)(n >> (i * 8));
}
static void fixture(uint8_t *f) {
    memset(f, 0, FILE_BYTES);
    memcpy(f, "\177ELF\2\1\1", 7);
    put16(f + 16, 2); put16(f + 18, 62); put32(f + 20, 1);
    put64(f + 24, BASE + 3); put64(f + 32, 64);
    put16(f + 52, 64); put16(f + 54, 56); put16(f + 56, 4);
    for (unsigned i = 0; i < 4; ++i) {
        uint8_t *p = f + 64 + i * 56;
        uint64_t offset = (i + 1u) * 2u * MIB;
        /* The kernel's per-CPU segment may have vaddr zero and an unaligned
         * physical address, while ELF offset/vaddr congruence still holds. */
        uint64_t physical = BASE + i * 2u * MIB + (i == 2 ? 4096u : 0u);
        put32(p, 1); put32(p + 4, i == 0 ? 5 : i == 3 ? 7 : 6);
        put64(p + 8, offset);
        put64(p + 16, i == 2 ? 0 : UINT64_C(0xffffffff81000000) + i * 2u * MIB);
        put64(p + 24, physical); put64(p + 32, 64); put64(p + 40, 96);
        put64(p + 48, 2u * MIB);
        memset(f + offset, (int)('A' + i), 64);
    }
}
static void rejected(uint8_t *file, uint8_t *ram, SkrMachine *machine) {
    SkrLinuxKernelElf before, out;
    memset(&before, 0x7d, sizeof before); out = before;
    memset(ram, 0xa5, RESERVE);
    assert(skr_linux_kernel_elf_install(machine, file, FILE_BYTES,
                BASE, RESERVE, &out) != SKR_LINUX_KERNEL_ELF_OK);
    assert(!memcmp(&out, &before, sizeof out));
    for (size_t i = 0; i < RESERVE; ++i) assert(ram[i] == 0xa5);
}
static unsigned mmio_calls;
static int mmio_read(void *c, uint64_t a, uint8_t *b, size_t n) {
    (void)c; (void)a; (void)b; (void)n; ++mmio_calls; return 0;
}
static int mmio_write(void *c, uint64_t a, const uint8_t *b, size_t n) {
    (void)c; (void)a; (void)b; (void)n; ++mmio_calls; return 0;
}
int main(void) {
    uint8_t *file = malloc(FILE_BYTES), *ram = malloc(FILE_BYTES);
    assert(file && ram);
    fixture(file);
    SkrLinuxKernelElf plan = {0};
    assert(skr_linux_kernel_elf_inspect(file, FILE_BYTES, BASE, RESERVE, &plan) == SKR_LINUX_KERNEL_ELF_OK);
    assert(plan.entry == BASE + 3 && plan.load_count == 4);
    SkrMachine machine = {0};
    assert(skr_machine_map_ram(&machine, BASE, ram, RESERVE, RWX) == SKR_MACHINE_OK);
    memset(ram, 0xa5, RESERVE);
    assert(skr_linux_kernel_elf_install(&machine, file, FILE_BYTES, BASE, RESERVE, &plan) == SKR_LINUX_KERNEL_ELF_OK);
    for (size_t i = 0; i < RESERVE; ++i) {
        uint8_t expected = 0;
        for (size_t j = 0; j < plan.load_count; ++j)
            if (i >= plan.loads[j].physical_address - BASE &&
                i - (plan.loads[j].physical_address - BASE) < 64)
                expected = (uint8_t)('A' + j);
        assert(ram[i] == expected);
    }
    /* Reject every malformed load before any guest write or output mutation. */
#define BAD32(at, value) do { fixture(file); put32(file + (at), (value)); rejected(file, ram, &machine); } while (0)
#define BAD64(at, value) do { fixture(file); put64(file + (at), (value)); rejected(file, ram, &machine); } while (0)
    BAD32(0, 0); BAD32(20, 2); BAD32(48, 1);
    BAD64(32, UINT64_MAX - 10); BAD32(56, 65535);
    BAD64(24, BASE + 64); BAD64(24, UINT64_C(0xffffffff81000003));
    BAD64(24, BASE + 2u * MIB); /* Non-executable initialized data. */
    BAD32(64, 3); BAD32(64 + 4, 2);
    BAD64(64 + 8, UINT64_MAX); BAD64(64 + 24, BASE - 1);
    BAD64(64 + 32, 97); BAD64(64 + 40, 0);
    BAD64(64 + 40, UINT64_MAX); BAD64(64 + 48, 2u * MIB + 1);
    BAD64(64 + 16, UINT64_MAX - 63); BAD64(64 + 16, UINT64_C(0xffffffff81000001));
    BAD64(64 + 56 + 24, BASE + 32); /* Physical overlap. */
    BAD64(64 + 56 + 8, 2u * MIB); /* Source file overlap. */
    BAD64(64 + 3 * 56 + 24, BASE + RESERVE); /* Last segment bounds. */
    fixture(file);
    assert(skr_linux_kernel_elf_inspect(file, 63, BASE, RESERVE, &plan) != SKR_LINUX_KERNEL_ELF_OK);
    assert(skr_linux_kernel_elf_inspect(file, FILE_BYTES, UINT64_MAX, RESERVE, &plan) != SKR_LINUX_KERNEL_ELF_OK);
    assert(skr_linux_kernel_elf_inspect(file, FILE_BYTES, BASE, UINT64_MAX, &plan) != SKR_LINUX_KERNEL_ELF_OK);
    assert(skr_linux_kernel_elf_inspect(file, FILE_BYTES, BASE, RESERVE,
                (SkrLinuxKernelElf *)(void *)(file + 4096)) == SKR_LINUX_KERNEL_ELF_ALIAS);
    /* Permission, MMIO and split backing rejection are also write-atomic. */
    SkrMachine denied = {0};
    assert(skr_machine_map_ram(&denied, BASE, ram, RESERVE, SKR_MACHINE_READ) == SKR_MACHINE_OK);
    rejected(file, ram, &denied);
    denied = (SkrMachine){0};
    assert(skr_machine_map_mmio(&denied, BASE, RESERVE,
                SKR_MACHINE_READ | SKR_MACHINE_WRITE, NULL,
                mmio_read, mmio_write) == SKR_MACHINE_OK);
    rejected(file, ram, &denied); assert(mmio_calls == 0);
    denied = (SkrMachine){0};
    assert(skr_machine_map_ram(&denied, BASE, ram, RESERVE / 2, RWX) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&denied, BASE + RESERVE / 2, ram + RESERVE / 2,
                RESERVE / 2, RWX) == SKR_MACHINE_OK);
    rejected(file, ram, &denied);
    /* File and result aliases cannot corrupt staged source bytes. */
    memcpy(ram, file, FILE_BYTES);
    assert(skr_linux_kernel_elf_install(&machine, ram, FILE_BYTES, BASE, RESERVE,
                &plan) == SKR_LINUX_KERNEL_ELF_ALIAS);
    assert(!memcmp(ram, file, FILE_BYTES));
    assert(skr_linux_kernel_elf_install(&machine, file, FILE_BYTES, BASE, RESERVE,
                (SkrLinuxKernelElf *)(void *)(ram + 4096)) == SKR_LINUX_KERNEL_ELF_ALIAS);
    assert(!memcmp(ram, file, FILE_BYTES));
    free(ram); free(file);
    puts("Kernel ELF: all four physical loads, exact entry, zero fill, bounds and atomic rejection PASS");
    return 0;
}
