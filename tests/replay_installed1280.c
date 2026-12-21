/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Synthetic loader data only. No kernel or guest instruction is executed. */
#ifdef SKR_REPLAY_INSTALLED1216
#include "replay_installed1216.h"
typedef ReplayInstalled1216 ExpectedOwner;
#define expected_prepare replay_installed1216_prepare
#define expected_close replay_installed1216_close
#else
#include "replay_installed1280.h"
typedef ReplayInstalled1280 ExpectedOwner;
#define expected_prepare replay_installed1280_prepare
#define expected_close replay_installed1280_close
#endif
#include "skrillex/virtio_split.h"
#include "skrillex/linux_bzimage.h"
#include "skrillex/linux_direct16.h"
#include "skrillex/linux_kernel_elf.h"
#include "skrillex/x64_mmu.h"
#include "replay_profile16.h"
#include "replay_rng_seed.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Preserve only the numeric extents of the historical stock control.
 * docs/evidence/p1-stock-expanded-pminub-20261218/final/run-01
 * runner.log 3e44d4cc2a097f47e038ef91fcefb62b3cc0752bc08fc35d8eb4e32f000cbf38
 * serial.log 1769bf52be2a74a03dafec4daab096f78d705914dc68ef6f970cf416e401d58e */
enum {
    KERNEL_BYTES = 15128968, INITRD_BYTES = 38792704, ELF_BYTES = 66692624,
    ELF_ENTRY = 0x01000090, OLD_INITRD = 0x5df01000
};
static const uint64_t old_e820[7][2] = {
    {0x00000000, 0x000a0000}, {0x000a0000, 0x00100000}, {0x00100000, 0x20000000},
    {0x20000000, 0x20200000}, {0x20200000, 0x40200000}, {0x40200000, 0x40400000},
    {0x40400000, 0x60400000}
};
static const uint64_t loads[4][5] = {
    { 2097152, 0x01000000, 37885304, 37885304, 5},
    {41943040, 0x03600000,  4689920,  4689920, 6},
    {48234496, 0x03a79000,   229376,   229376, 6},
    {48959488, 0x03ab1000, 16052224, 16052224, 7}
};

/* The expected geometry is independent of the installed adapter. */
#if defined(SKR_REPLAY_INSTALLED1216) && SKR_REPLAY_INSTALLED1216 == 1
enum { HOSTED_MIB = 1216, OTHER_MIB = 1280, LAST_MIB = 192, TAIL_MIB = 320,
       TOP = 0x4c400000, EXPECTED_INITRD = 0x49f01000, VALID_LEAVES = 608 };
#else
enum { HOSTED_MIB = 1280, OTHER_MIB = 1216, LAST_MIB = 256, TAIL_MIB = 256,
       TOP = 0x50400000, EXPECTED_INITRD = 0x4df01000, VALID_LEAVES = 640 };
#endif
enum { M = 1048576, LOW = 16 * M, PAGE = 4096,
       BOOT = SKR_LINUX_DIRECT16_BOOT_PARAMS, PROTECTED = 2560 };
_Static_assert(1024 + LAST_MIB == HOSTED_MIB && HOSTED_MIB == 2 * VALID_LEAVES, "RAM");
_Static_assert(0x40400000 + LAST_MIB * M == TOP && TOP + TAIL_MIB * M == 0x60400000, "E820");
_Static_assert(OLD_INITRD - TAIL_MIB * M == EXPECTED_INITRD, "initrd displacement");
static const char command[] = "console=tty0 console=ttyS0,115200 nokaslr";
static uint8_t *kernel, *disk;

static void put(uint8_t *p, uint64_t n, unsigned count) {
    for (unsigned i = 0; i < count; ++i) p[i] = (uint8_t)(n >> (8 * i));
}

static void header(uint32_t limit) {
    memset(kernel, 0, PAGE);
    kernel[0x1f1] = 4;
    put(kernel + 0x1f4, (KERNEL_BYTES - PROTECTED) / 16, 4);
    put(kernel + 0x1fe, 0xaa55, 2);
    memcpy(kernel + 0x200, "\xeb\x6aHdrS", 6);
    put(kernel + 0x206, 0x20f, 2);
    kernel[0x211] = 1;
    put(kernel + 0x22c, limit, 4);
    put(kernel + 0x230, 2 * M, 4);
    kernel[0x234] = 1;
    put(kernel + 0x236, 1, 2);
    put(kernel + 0x238, PAGE - 1, 4);
    put(kernel + 0x258, LOW, 8);
    put(kernel + 0x260, 128 * M, 4); /* Largest accepted native ELF reservation. */
    put(kernel + 0x268, 1024, 4);
    uint8_t *ki = kernel + PROTECTED + 1024;
    memcpy(ki, "LToP", 4);
    put(ki + 4, 16, 4); put(ki + 8, 16, 4); put(ki + 12, 0x80000009u, 4);
}

static void original_contract(void) {
    ReplayProfile16 p = {0};
    SkrMachine m = {0};
    assert(!replay_profile16_prepare(&p, &m, kernel, KERNEL_BYTES, disk, INITRD_BYTES, 1280, command));
    assert(!m.region_count && !p.reservations[0]);
    assert(!replay_profile16_prepare(&p, &m, kernel, KERNEL_BYTES, disk, INITRD_BYTES, 1216, command));
    assert(!m.region_count && !p.reservations[0]);
    /* A real installer still rejects a shortened third descriptor. */
    SkrLinuxDirect16RamDescriptor banks[] = {
        {0, UINT64_C(0x100000000), 512 * M, 0, 0},
        {0x20200000, UINT64_C(0x120000000), 512 * M, 0, 0},
        {0x40400000, UINT64_C(0x140000000), 256 * M, 0, 0}};
    SkrLinuxDirect16Inputs in = {.kernel = (const uint8_t *)(uintptr_t)0x40000000,
        .kernel_size = KERNEL_BYTES, .kernel_reservation_size = 16 * M,
        .initramfs = (const uint8_t *)(uintptr_t)0x42000000, .initramfs_size = INITRD_BYTES,
        .initramfs_reservation_size = 38 * M, .ram = banks, .ram_count = 3, .generation = 1,
        .lease_generation = 1, .lease_digest = {1}};
    uint8_t mailbox[4096] = {0};
    assert(skr_linux_direct16_encode_inputs(0x200000, &in, mailbox, sizeof mailbox)
           == SKR_LINUX_DIRECT16_CAPACITY);
    banks[2].bytes = 192 * M;
    assert(skr_linux_direct16_encode_inputs(0x200000, &in, mailbox, sizeof mailbox)
           == SKR_LINUX_DIRECT16_CAPACITY);
    for (unsigned mib = 1536; mib <= 3072; mib *= 2) {
        m = (SkrMachine){0};
        assert(replay_profile16_prepare(&p, &m, kernel, KERNEL_BYTES, disk, INITRD_BYTES, mib, command));
        assert(p.layout.installer_capable && p.layout.total_usable_bytes == (uint64_t)mib * M);
        assert(p.layout.target_3gib == (mib == 3072));
        if (mib == 1536) {
            assert(p.layout.initrd_address == OLD_INITRD);
            assert(p.layout.initrd_address >= TOP && p.layout.e820_count == 7);
        }
        replay_profile16_close(&p);
    }
}

static void validate_mapping(ReplayInstalled *p, int cold) {
    const uint8_t *boot = p->allocation + BOOT;
    assert(p->mapped_bytes == HOSTED_MIB * M && p->e820_ram_bytes == HOSTED_MIB * M - 0x60000);
    assert(p->machine->region_count == 3 && p->initrd_at == OLD_INITRD - TAIL_MIB * M);
    assert(p->initrd_at == EXPECTED_INITRD && p->initrd_size == INITRD_BYTES);
    assert(p->initrd_at + ((INITRD_BYTES + PAGE - 1) & ~(PAGE - 1)) == TOP);
    const uint32_t bases[] = {0, 0x20200000, 0x40400000};
    for (size_t i = 0; i < 3; ++i) {
        const SkrMachineRegion *r = &p->machine->regions[i];
        const size_t size = (i == 2 ? LAST_MIB : 512) * M;
        assert(r->base == bases[i] && r->last == bases[i] + size - 1);
        assert(r->ram == p->allocation + i * 512 * M);
        assert(r->permissions == (SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE));
    }
    assert(!memcmp(p->allocation + SKR_LINUX_DIRECT16_COMMAND_LINE, command, sizeof command));
    assert(skr_linux_direct16_load_le32(boot + 0x218) == p->initrd_at);
    assert(skr_linux_direct16_load_le32(boot + 0x21c) == p->initrd_size);
    assert(skr_linux_direct16_load_le32(boot + 0x228) == SKR_LINUX_DIRECT16_COMMAND_LINE);
    assert(boot[0x1e8] == 8);
    uint64_t sum = 0, end = 0;
    SkrLinuxE820Entry retained[8];
    for (unsigned i = 0; i < 8; i++) {
        const uint8_t *e = boot + 0x2d0 + 20 * i;
        const uint64_t base = skr_linux_direct16_load_le64(e);
        const uint64_t len = skr_linux_direct16_load_le64(e + 8);
        const uint32_t type = skr_linux_direct16_load_le32(e + 16);
        retained[i] = (SkrLinuxE820Entry){base, len, type};
        assert(end == base && len && type == 1 + (i % 2));
        end = base + len;
        if (type == 1) sum += len;
        if (i < 6) assert(base == old_e820[i][0] && end == old_e820[i][1]);
        if (i == 6) assert(base == old_e820[i][0] && end == TOP && len == LAST_MIB * M);
        if (i == 7) assert(base == TOP && end == old_e820[6][1] && len == TAIL_MIB * M);
    }
    assert(sum == p->e820_ram_bytes);
    uint8_t rejected[SKR_LINUX_BOOT_PARAMS_BYTES];
    const SkrLinuxBzImageOptions old = {.command_line_address = SKR_LINUX_DIRECT16_COMMAND_LINE,
        .initrd_address = OLD_INITRD, .initrd_size = INITRD_BYTES};
    assert(skr_linux_bzimage_build_zero_page_options(kernel, KERNEL_BYTES, KERNEL_BYTES,
               retained, 8, &old, rejected) == SKR_LINUX_BZIMAGE_INVALID_ARGUMENT);
    const uint8_t *span = NULL;
    assert(skr_machine_ram_span(p->machine, p->initrd_at, INITRD_BYTES, SKR_MACHINE_READ, &span) == SKR_MACHINE_OK);
    assert(!memcmp(span, disk, INITRD_BYTES));
    /* Valid on 1280 only. Reject the old placement even though it remains
     * within the original 1536 MiB guest address envelope. */
    const SkrLinuxBzImageOptions prior = {.command_line_address = SKR_LINUX_DIRECT16_COMMAND_LINE,
        .initrd_address = 0x4df01000, .initrd_size = INITRD_BYTES};
    assert(skr_linux_bzimage_build_zero_page_options(kernel, KERNEL_BYTES, KERNEL_BYTES,
               retained, 8, &prior, rejected) == (HOSTED_MIB == 1280 ?
               SKR_LINUX_BZIMAGE_OK : SKR_LINUX_BZIMAGE_INVALID_ARGUMENT));
    assert((skr_machine_ram_span(p->machine, prior.initrd_address, INITRD_BYTES,
                                 SKR_MACHINE_READ, &span) == SKR_MACHINE_OK) == (HOSTED_MIB == 1280));
    assert(skr_machine_ram_span(p->machine, TOP - 1, 2, SKR_MACHINE_READ, &span) != SKR_MACHINE_OK);
    assert(skr_machine_ram_span(p->machine, OLD_INITRD, INITRD_BYTES, SKR_MACHINE_READ, &span) != SKR_MACHINE_OK);
    assert(skr_machine_read(p->machine, TOP, &sum, 1) == SKR_MACHINE_UNMAPPED);
    assert(skr_machine_write(p->machine, TOP, &sum, 1) == SKR_MACHINE_UNMAPPED);
    const SkrX64MmuConfig mmu = {.cr3 = SKR_LINUX_DIRECT16_PML4, .physical_address_bits = 36,
        .write_protect = 1, .nx_enabled = 1, .cr4 = SKR_X64_CR4_PAE | SKR_X64_CR4_PSE};
    unsigned valid = 0;
    for (unsigned i = 0; i < 2048; ++i) {
        const uint64_t addr = (uint64_t)i * 2 * M;
        const int ram = addr < TOP && addr != 0x20000000 && addr != 0x40200000;
        SkrX64MmuResult result;
        const SkrX64MmuStatus status = skr_x64_mmu_probe(p->machine, &mmu, addr, SKR_X64_MMU_READ, 0, &result);
        assert(status == (ram ? SKR_X64_MMU_OK : SKR_X64_MMU_PAGE_FAULT));
        const uint32_t pd[] = {SKR_LINUX_DIRECT16_PD0, SKR_LINUX_DIRECT16_PD1,
                               SKR_LINUX_DIRECT16_PD2, SKR_LINUX_DIRECT16_PD3};
        const uint8_t *leaf = p->allocation + pd[i / 512] + 8 * (i % 512);
        assert(result.table_address == (uint64_t)(leaf - p->allocation));
        if (cold) assert(skr_linux_direct16_load_le64(leaf) == (ram ? (addr | 0x83u) : 0));
        if (ram) {
            ++valid;
            assert(result.physical_address == addr && result.page_size == 2 * M);
        }
        assert((skr_machine_ram_span(p->machine, addr, 2 * M, SKR_MACHINE_READ, &span) == SKR_MACHINE_OK) == ram);
        /* First write stages A/D bits. The repeat traverses already-set
         * entries. Unmapped windows must fault under both paths. */
        for (int repeat = 0; repeat < 2; ++repeat) {
            const uint64_t last = addr + 2 * M - 1;
            assert(skr_x64_mmu_touch(p->machine, &mmu, last, SKR_X64_MMU_WRITE, 0, &result) == status);
            if (ram) assert(result.physical_address == last);
            assert(skr_linux_direct16_load_le64(leaf) == (ram ? (addr | 0xe3u) : 0));
        }
    }
    assert(valid == VALID_LEAVES);
    assert(skr_linux_direct16_load_le64(p->allocation + SKR_LINUX_DIRECT16_GDT + 16) == UINT64_C(0x00af9b000000ffff));
    assert(skr_linux_direct16_load_le64(p->allocation + SKR_LINUX_DIRECT16_GDT + 24) == UINT64_C(0x00cf93000000ffff));
}

static SkrVirtioSplitDisposition complete(void *ctx, const SkrVirtioSplitSegment *s,
                                          size_t count, uint32_t *used) {
    unsigned *calls = ctx;
    ++*calls;
    assert(count == 1 && s->length == 1 && s->device_writable && s->writable);
    s->writable[0] = 0x71;
    *used = 1;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

static int unexpected_mmio(void *ctx, uint64_t off, const uint8_t *bytes, size_t count) {
    (void)ctx; (void)off; (void)bytes; (void)count;
    assert(!"RAM-only DMA entered MMIO");
    return 0;
}

static void dma(ReplayInstalled *p) {
    assert(skr_machine_map_mmio(p->machine, 0xf0003000, 512, SKR_MACHINE_WRITE,
                                NULL, NULL, unexpected_mmio) == SKR_MACHINE_OK);
    const SkrVirtioSplitLayout ring = {0x300000, 0x301000, 0x302000, 2};
    SkrVirtioSplit q = {0};
    assert(skr_virtio_split_init(&q, p->machine, ring) == SKR_VIRTIO_SPLIT_OK);
    uint8_t *desc = p->allocation + ring.descriptors;
    uint8_t *avail = p->allocation + ring.available;
    unsigned calls = 0;
    put(avail + 2, 1, 2);
    put(desc + 12, 2, 2);
    /* A contiguous host allocation must not permit DMA across a guest hole. */
    const uint64_t bad[] = {0x1fffffff, 0x20000000, 0x401fffff, 0x40200000, TOP - 1, TOP,
                            HOSTED_MIB == 1216 ? 0x4df01000 : 0x50401000,
                            OLD_INITRD, 0x603ffffe, 0xf0003000};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        put(desc, bad[i], 8); put(desc + 8, 2, 4);
        assert(skr_virtio_split_service(&q, complete, &calls, NULL) == SKR_VIRTIO_SPLIT_MEMORY_FAULT);
        assert(!calls && !q.completed);
    }
    put(desc, TOP - 1, 8); put(desc + 8, 1, 4);
    assert(skr_virtio_split_service(&q, complete, &calls, NULL) == SKR_VIRTIO_SPLIT_OK);
    assert(calls == 1 && q.completed == 1 && p->allocation[p->mapped_bytes - 1] == 0x71);
}

static ssize_t fake_seed(void *ctx, void *bytes, size_t size, unsigned flags) {
    (void)ctx; (void)flags;
    memset(bytes, 0x42, size); return (ssize_t)size;
}

static void loader_checks(ReplayInstalled *p) {
    /* Non-executable artificial ELF fields with the archived physical LOAD
     * extents. Virtual addresses and content are deliberately synthetic. */
    uint8_t *elf = calloc(1, ELF_BYTES);
    assert(elf);
    memcpy(elf, "\177ELF\2\1\1", 7);
    put(elf + 16, 2, 2); put(elf + 18, 62, 2); put(elf + 20, 1, 4);
    put(elf + 24, ELF_ENTRY, 8); put(elf + 32, 64, 8);
    put(elf + 52, 64, 2); put(elf + 54, 56, 2); put(elf + 56, 4, 2);
    for (size_t i = 0; i < 4; ++i) {
        uint8_t *h = elf + 64 + i * 56;
        const uint64_t *v = loads[i];
        put(h, 1, 4); put(h + 4, v[4], 4);
        put(h + 8, v[0], 8); put(h + 16, v[0], 8); put(h + 24, v[1], 8);
        put(h + 32, v[2], 8); put(h + 40, v[3], 8); put(h + 48, 2 * M, 8);
        elf[v[0]] = (uint8_t)(0x60 + i);
    }
    SkrLinuxKernelElf result;
    assert(skr_linux_kernel_elf_install(p->machine, elf, ELF_BYTES, LOW, p->kernel_init_size,
                                         &result) == SKR_LINUX_KERNEL_ELF_OK);
    assert(result.entry == ELF_ENTRY && result.load_count == 4);
    for (size_t i = 0; i < 4; ++i) assert(p->allocation[loads[i][1]] == 0x60 + i);
    free(elf);
    const ReplayRngSeedRange ranges[] = {{0, SKR_LINUX_DIRECT16_LOW_BOOT_END},
        {LOW, p->kernel_init_size}, {p->initrd_at, p->initrd_size}};
    const ReplayRngSeedLayout layout = {BOOT, REPLAY_RNG_SEED_ADDRESS, ranges, 3};
    uint8_t scratch[REPLAY_RNG_SEED_BYTES] = {0};
    assert(replay_rng_seed_install(p->machine, kernel, KERNEL_BYTES, &layout, scratch, fake_seed, NULL));
    assert(!replay_rng_seed_install(p->machine, kernel, KERNEL_BYTES, &layout, scratch, fake_seed, NULL));
    assert(skr_linux_direct16_load_le64(p->allocation + BOOT + 0x250) == REPLAY_RNG_SEED_ADDRESS);
    validate_mapping(p, 0);
}

static void negatives(void) {
    ReplayInstalled p = {0};
    SkrMachine machine = {0};
    char long_cmd[PAGE + 1]; memset(long_cmd, 'a', PAGE); long_cmd[PAGE] = 0;
    const unsigned mismatch[] = {0, 1536, 1248, OTHER_MIB, HOSTED_MIB - 1, HOSTED_MIB + 1};
    for (size_t i = 0; i < sizeof mismatch / sizeof mismatch[0]; ++i) {
        assert(!replay_installed_prepare(&p, &machine, mismatch[i], kernel, KERNEL_BYTES, disk, INITRD_BYTES, command));
        assert(!p.allocation && !p.machine && !p.mapped_bytes && !machine.region_count);
    }
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, INITRD_BYTES, long_cmd));
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, 64, disk, INITRD_BYTES, command));
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, 0, command));
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, kernel, 1, command));
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, INITRD_BYTES,
                                     (const char *)kernel));
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, 512 * M + 1, command));
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, 128 * M + 1, disk, INITRD_BYTES, command));
    const uint32_t invalid[][2] = {{0x230, 3}, {0x238, 3}, {0x258, 0}, {0x260, 0xffffffff}, {0x22c, LOW - 1}};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        header(UINT32_MAX);
        put(kernel + invalid[i][0], invalid[i][1], 4);
        assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, INITRD_BYTES, command));
        assert(!p.allocation && !p.machine && !machine.region_count);
    }
    header(0x37ffffff);
    assert(replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, INITRD_BYTES, command));
    assert(p.initrd_at == 0x35b01000);
    assert(replay_installed_close(&p));

    /* A page plus one byte needs two full pages. Losing one byte below
     * either inclusive ceiling must not straddle a gap or the kernel. */
    const uint32_t edges[][2] = {
        {TOP - 1, TOP - 2 * PAGE}, {TOP - 2, TOP - 3 * PAGE},
        {0x40401fff, 0x40400000}, {0x40401ffe, 0x401fe000},
        {LOW + 128 * M + 2 * PAGE - 1, LOW + 128 * M},
        {LOW + 128 * M + 2 * PAGE - 2, 0}
    };
    disk[PAGE] = 0x37;
    for (size_t i = 0; i < sizeof edges / sizeof edges[0]; ++i) {
        header(edges[i][0]);
        const uint32_t at = edges[i][1];
        assert(replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, PAGE + 1,
                                        command) == (at != 0));
        if (at) {
            const uint8_t *bytes = NULL;
            assert(p.initrd_at == at && p.initrd_size == PAGE + 1);
            assert(skr_machine_ram_span(&machine, at, 2 * PAGE, SKR_MACHINE_READ, &bytes) == SKR_MACHINE_OK);
            assert(!memcmp(bytes, disk, PAGE + 1) && !bytes[PAGE + 1] && !bytes[2 * PAGE - 1]);
            assert(replay_installed_close(&p));
        }
        assert(!p.allocation && !p.machine && !p.mapped_bytes && !machine.region_count);
    }
}

int main(void) {
    _Static_assert(_Generic((ReplayInstalled *)0, ExpectedOwner *: 1, default: 0), "owner ABI");
    int (*volatile prepare_symbol)(ExpectedOwner *, SkrMachine *, unsigned, const uint8_t *,
                                   size_t, const uint8_t *, size_t, const char *) = expected_prepare;
    int (*volatile close_symbol)(ExpectedOwner *) = expected_close;
    assert(replay_installed_prepare == prepare_symbol);
    assert(replay_installed_close == close_symbol);
    kernel = calloc(1, KERNEL_BYTES); disk = calloc(1, INITRD_BYTES);
    assert(kernel && disk);
    disk[0] = 0x87; disk[INITRD_BYTES - 1] = 0xa1;
    header(0x7fffffff);
    original_contract();
    ReplayInstalled p = {0};
    SkrMachine machine = {0};
    assert(replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, INITRD_BYTES, command));
    assert(!replay_installed_prepare(&p, &machine, HOSTED_MIB, kernel, KERNEL_BYTES, disk, INITRD_BYTES, command));
    validate_mapping(&p, 1);
    loader_checks(&p);
    dma(&p);
    printf("host-only fixture: backing=%zu e820_ram=%llu initrd=%08x leaves=%u/2048 installer_capable=false\n",
           p.mapped_bytes, (unsigned long long)p.e820_ram_bytes, p.initrd_at, (unsigned)VALID_LEAVES);
    assert(replay_installed_close(&p) && !p.allocation && !p.machine && !machine.region_count);
    assert(!replay_installed_close(&p));
    negatives();
    free(kernel); free(disk);
    printf("PASS: original installer rejects %u, accepts 1536/3072; hosted layout, MMU, ELF and setup_data\n",
           (unsigned)HOSTED_MIB);
    return 0;
}
