/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_COMPLETION_H
#define SKR_LD16_COMPLETION_H

#include "linux_direct16_map.h"
#include "linux_direct16_session.h"
#include "skrillex/x64_run.h"

#include <string.h>

static inline uint32_t ld16_snapshot_word(const uint8_t *page, unsigned i) {
    return skr_linux_direct16_load_le32(page + 4u * i);
}

static inline uint64_t ld16_snapshot_pair(const uint8_t *page, unsigned i) {
    return skr_linux_direct16_load_le64(page + 4u * i);
}

/* Host-side check of one immutable terminal snapshot. Use the independently
 * decoded attempt inputs and TTBR0 from the matching linked image. Never
 * follow asset or RAM pointers. A coherent halt proves neither board
 * ownership nor the presence of a userspace witness in the serial stream. */
static inline int ld16_completion_valid(
    const SkrLinuxDirect16Inputs *in, const SkrLinuxDirect16Report *report,
    const uint8_t *page, size_t bytes, uint64_t expected_ttbr0) {
    const uintptr_t runtime = SKR_LD_CACHE_MMU_PROFILE14_RUNTIME;
    if (!in || !report || !page || bytes != SKR_LINUX_DIRECT16_MAILBOX_BYTES)
        return 0;

    /* The generic ABI also admits intermediate and reference-only reports.
     * Bind the final report and the whole input span to this snapshot. */
    uint8_t encoded[SKR_LINUX_DIRECT16_MAILBOX_BYTES] = {0};
    if (skr_linux_direct16_encode_inputs(runtime, in, encoded, sizeof encoded) ||
        skr_linux_direct16_report_encode(report, encoded, sizeof encoded) ||
        memcmp(page, encoded, 4u * SKR_LINUX_DIRECT16_REPORT_WORDS) ||
        memcmp(page + 4u * SKR_LINUX_DIRECT16_INPUT_WORD,
               encoded + 4u * SKR_LINUX_DIRECT16_INPUT_WORD,
               4u * (SKR_LINUX_DIRECT16_TELEMETRY_WORD - SKR_LINUX_DIRECT16_INPUT_WORD)))
        return 0;

    const uint32_t *r = report->words;
    const uint64_t total = ld16_snapshot_pair(page, SKR_LD16_I_TOTAL_USABLE_LO);
    const uint64_t boot_end = ld16_snapshot_pair(page, SKR_LD16_R_BOOT_REQUIRED_END_LO);
    const unsigned flags = SKR_LINUX_DIRECT16_REPORT_F_LAYOUT |
        SKR_LINUX_DIRECT16_REPORT_F_INSTALLER_CAPABLE |
        (total >= SKR_LINUX_DIRECT16_TARGET_BYTES ? SKR_LINUX_DIRECT16_REPORT_F_TARGET_3GIB : 0);
    if (r[SKR_LD16_R_STATUS] != SKR_LINUX_DIRECT16_OK ||
        r[SKR_LD16_R_RUNTIME_STATUS] != TERMINAL || r[SKR_LD16_R_FLAGS] != flags ||
        r[SKR_LD16_R_DESCRIPTOR_COUNT] != in->ram_count ||
        r[SKR_LD16_R_DESCRIPTOR_CRC32C] != in->descriptor_crc32c ||
        r[SKR_LD16_R_INPUT_CRC32C] != in->input_crc32c ||
        in->descriptor_crc32c != ld16_snapshot_word(page, SKR_LD16_I_DESCRIPTOR_CRC32C) ||
        in->input_crc32c != ld16_snapshot_word(page, SKR_LD16_I_INPUT_CRC32C) ||
        ld16_snapshot_pair(page, SKR_LD16_R_LEASE_GENERATION_LO) != in->lease_generation ||
        memcmp(r + SKR_LD16_R_LEASE_DIGEST, in->lease_digest, sizeof in->lease_digest) ||
        ld16_snapshot_pair(page, SKR_LD16_R_STORAGE_GENERATION_LO) ||
        r[SKR_LD16_R_STORAGE_STATUS] || r[SKR_LD16_R_ALLOCATION_CALLS] ||
        ld16_snapshot_pair(page, SKR_LD16_R_TOTAL_USABLE_LO) != total ||
        ld16_snapshot_pair(page, SKR_LD16_R_GUEST_END_LO) !=
            ld16_snapshot_pair(page, SKR_LD16_I_GUEST_END_LO) ||
        r[SKR_LD16_R_E820_COUNT] != 2 * in->ram_count + 1 ||
        boot_end <= SKR_LINUX_DIRECT16_KERNEL_BASE || boot_end > in->ram[0].bytes ||
        r[SKR_LD16_R_INITRD_BYTES] != in->initramfs_size)
        return 0;

    /* The generic report constrains the initrd to guest_end, which can
     * include holes. The complete page-rounded image must fit one bank. */
    const uint64_t initrd = r[SKR_LD16_R_INITRD_ADDRESS];
    const uint64_t mask = SKR_LINUX_DIRECT16_PAGE_BYTES - 1u;
    const uint64_t initrd_end = (initrd + in->initramfs_size + mask) & ~mask;
    size_t bank = 0;
    for (; bank < in->ram_count; ++bank)
        if (initrd >= in->ram[bank].guest_base &&
            initrd_end <= in->ram[bank].guest_base + in->ram[bank].bytes)
            break;
    if (bank == in->ram_count) return 0;

    /* Rebuild into private host memory. This applies the same sparse window
     * budget, full reservations and skr_linux_direct16_tcr_plan as EL3. */
    SkrLinuxDirectCacheMmuSpan spans[SKR_LD16_MMU_MAX_SPANS];
    const size_t count = ld16_decoded_spans(runtime, in, spans, SKR_LD16_MMU_MAX_SPANS);
    SkrLinuxDirectCacheMmuTables scratch;
    const uint64_t mmfr0 = ld16_snapshot_pair(page, SKR_LD16_R_MMFR0_LO);
    uint64_t tcr;
    if (!count || expected_ttbr0 < runtime + 0x4000 ||
        expected_ttbr0 > runtime + STACK_START - sizeof scratch ||
        ld16_snapshot_pair(page, SKR_LD16_R_TTBR0_LO) != expected_ttbr0 ||
        r[SKR_LD16_R_PARANGE] != (mmfr0 & 15) ||
        !skr_linux_direct16_mmu_build(&scratch, expected_ttbr0, spans, count, mmfr0, &tcr) ||
        ld16_snapshot_pair(page, SKR_LD16_R_TCR_LO) != tcr ||
        ld16_snapshot_pair(page, SKR_LD16_R_MAIR_LO) != 0x44ff ||
        ld16_snapshot_pair(page, SKR_LD16_R_SCTLR_LO) != 0x30c51835)
        return 0;
    uint64_t maximum = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint64_t end = spans[i].address + spans[i].size;
        if (end > maximum) maximum = end;
    }
    if (ld16_snapshot_pair(page, SKR_LD16_R_MAXIMUM_PHYSICAL_END_LO) != maximum)
        return 0;

    /* The entry code clears the complete exception record and COM1 ring. */
    for (unsigned i = CURRENT_EL + 1; i < MMU_STATUS; ++i)
        if (ld16_snapshot_word(page, i)) return 0;
    const uint32_t used = ld16_snapshot_word(page, STACK_USED);
    if (ld16_snapshot_word(page, STATE) != TERMINAL ||
        ld16_snapshot_word(page, CURRENT_EL) != 12 ||
        ld16_snapshot_word(page, MMU_STATUS) || ld16_snapshot_word(page, LAYOUT_STATUS) ||
        ld16_snapshot_word(page, GUEST_STATUS) != SKR_X64_RUN_HALTED ||
        !ld16_snapshot_pair(page, RETIRED) || !ld16_snapshot_pair(page, CALLS) ||
        ld16_snapshot_word(page, ACCOUNTING) || ld16_snapshot_word(page, TX_OVERFLOW) ||
        (ld16_snapshot_pair(page, MIDR) & UINT64_C(0xff00fff0)) != UINT64_C(0x4100d070) ||
        !(ld16_snapshot_pair(page, CPUECTLR) & (UINT64_C(1) << 6)) ||
        r[SKR_LD16_R_STACK_LEASE] != STACK_TOP - STACK_START ||
        r[SKR_LD16_R_STACK_USABLE] != STACK_TOP - GUARD_END ||
        !used || used > STACK_TOP - GUARD_END || used != r[SKR_LD16_R_STACK_HIGH_WATER] ||
        r[SKR_LD16_R_STACK_GUARD_OK] != 1 || ld16_snapshot_word(page, GUARD_OK) != 1 ||
        ld16_snapshot_word(page, SKR_LINUX_DIRECT16_STOP_WORD) != SKR_LINUX_DIRECT16_STOP_VALUE ||
        ld16_snapshot_word(page, TX_CRC) != skr_linux_direct16_crc32c(page + SERIAL_OFFSET, RING))
        return 0;
    for (uint32_t i = ld16_snapshot_word(page, TX_LENGTH); i < RING; ++i)
        if (page[SERIAL_OFFSET + i]) return 0;
    return 1;
}

#endif
