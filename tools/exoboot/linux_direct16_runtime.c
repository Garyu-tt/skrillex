/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared A57 ABI2 entry. Only the isolated test build has a virt map. */
#ifdef SKR_LINUX_DIRECT16_VIRT
#include "linux_direct16_virt.h"
#include "linux_direct16_session.h"
#else
#include "linux_direct16_receiver.h"
#endif

#if !defined(SKR_LINUX_DIRECT16_ABI2) || !defined(SKR_X64_NATIVE_FIXED_CACHE) || \
    defined(SKR_LINUX_DIRECT16_STORAGE)
#error "The ABI2 entry requires the fixed native arena and no storage service"
#endif

static void put64(volatile uint32_t *words, unsigned index, uint64_t n) {
    words[index] = (uint32_t)n;
    words[index + 1] = (uint32_t)(n >> 32);
}

static void barrier(void) { __asm__ volatile("dsb sy" ::: "memory"); }

void linux_direct_runtime_main(uint8_t *runtime) {
    uint8_t *page = runtime + SKR_LINUX_DIRECT16_MAILBOX_OFFSET;
    volatile uint32_t *m = (volatile uint32_t *)page;
    Console console = {m, page + SERIAL_OFFSET};
    SkrLinuxDirect16Inputs inputs;
    SkrLinuxDirect16RamDescriptor ram[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    SkrLinuxDirect16Report report = {0};
    SkrLinuxDirectCacheMmuReadback mmu = {0};
#ifdef SKR_LINUX_DIRECT16_VIRT
    SkrLinuxDirectCacheMmuSpan spans[LD16_VIRT_SPANS];
#else
    Ld16InputManifest manifest;
#endif
    volatile uint8_t *stop = NULL;
    unsigned state = BAD_INPUT;

    m[LAYOUT_STATUS] = skr_linux_direct16_decode_inputs((uintptr_t)runtime, page,
        SKR_LINUX_DIRECT16_MAILBOX_BYTES, &inputs, ram, &stop);
    if (m[LAYOUT_STATUS] || stop != page + 4 * SKR_LINUX_DIRECT16_STOP_WORD) goto done;
#ifdef SKR_LINUX_DIRECT16_VIRT
    if (!ld16_virt_spans((uintptr_t)runtime, &inputs, spans)) goto done;
#endif

    state = BAD_MMU;
    m[MMU_STATUS] = skr_linux_direct_cache_mmu_prepare(m[CURRENT_EL], &mmu);
    put64(m, MIDR, mmu.midr);
    put64(m, CPUECTLR, mmu.cpuectlr);
    if (m[MMU_STATUS]) goto done;
    m[MMU_STATUS] = skr_linux_direct16_mmu_enable(m[CURRENT_EL], runtime, &inputs,
#ifndef SKR_LINUX_DIRECT16_VIRT
                                                  &manifest,
#endif
                                                  &mmu);
    if (m[MMU_STATUS]) goto done;

    m[STATE] = READY;
    /* Only use identity views after the platform has validated the complete
     * lease and installed the matching EL3 tables. */
#ifdef SKR_LINUX_DIRECT16_VIRT
    SkrLinuxDirect16BackingView views[LD16_VIRT_BANKS];
    const size_t count = LD16_VIRT_BANKS;
#else
    SkrLinuxDirect16BackingView views[SKR_LINUX_DIRECT16_MAX_DESCRIPTORS];
    const size_t count = inputs.ram_count;
#endif
    for (size_t i = 0; i < count; ++i)
        views[i] = (SkrLinuxDirect16BackingView){
            .backing_physical = ram[i].backing_physical,
            .bytes = (uint8_t *)(uintptr_t)ram[i].backing_physical,
            .size = ram[i].bytes};
#ifdef SKR_LINUX_DIRECT16_VIRT
    state = ld16_run_guest((uintptr_t)runtime, &inputs, views, count,
                           &console, &report);
#else
    state = ld16_run_guest_verified((uintptr_t)runtime, &inputs, views, count,
                                    &console, &report, &manifest);
#endif
done:
    m[TX_CRC] = skr_linux_direct16_crc32c(console.serial, RING);
    size_t first = STACK_START;
    while (first < STACK_TOP && runtime[first] == 0xa5) ++first;
    m[STACK_USED] = STACK_TOP - first;
    m[GUARD_OK] = first >= GUARD_END;
    if (!m[GUARD_OK]) state = BAD_STACK;

    if (report.words[SKR_LD16_R_MAGIC] == SKR_LINUX_DIRECT16_REPORT_MAGIC) {
        uint32_t *r = report.words;
        r[SKR_LD16_R_STATUS] = state == TERMINAL ? SKR_LINUX_DIRECT16_OK :
                              SKR_LINUX_DIRECT16_MACHINE_REJECTED;
        r[SKR_LD16_R_RUNTIME_STATUS] = state;
        put64(r, SKR_LD16_R_MMFR0_LO, mmu.mmfr0);
        r[SKR_LD16_R_PARANGE] = mmu.mmfr0 & 15;
        put64(r, SKR_LD16_R_TCR_LO, mmu.tcr);
        put64(r, SKR_LD16_R_TTBR0_LO, mmu.ttbr0);
        put64(r, SKR_LD16_R_MAIR_LO, mmu.mair);
        put64(r, SKR_LD16_R_SCTLR_LO, mmu.sctlr);
        r[SKR_LD16_R_STACK_LEASE] = STACK_TOP - STACK_START;
        r[SKR_LD16_R_STACK_USABLE] = STACK_TOP - GUARD_END;
        r[SKR_LD16_R_STACK_HIGH_WATER] = m[STACK_USED];
        r[SKR_LD16_R_STACK_GUARD_OK] = m[GUARD_OK];
        if (skr_linux_direct16_report_finalize(&report) == SKR_LINUX_DIRECT16_OK) {
            for (unsigned i = 1; i < SKR_LINUX_DIRECT16_REPORT_WORDS; ++i)
                m[i] = r[i];
            barrier();
            m[0] = r[0];
        } else state = BAD_REPORT;
    }
    m[STATE] = state;
    barrier();
    /* The mailbox is NC after enable. Publish STOP last, in one aligned store. */
    m[SKR_LINUX_DIRECT16_STOP_WORD] = SKR_LINUX_DIRECT16_STOP_VALUE;
    barrier();
}
