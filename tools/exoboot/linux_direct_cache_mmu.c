/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "linux_direct_cache_mmu.h"

#include "skrillex/linux_direct.h"

#ifndef SKR_LINUX_DIRECT_CACHE_MMU
#error "linux_direct_cache_mmu.c is only for the isolated cache/MMU runtime"
#endif
#ifndef SKR_LINUX_DIRECT_PROGRESS
#error "the cache/MMU experiment requires the diagnostic progress journal"
#endif

#ifdef SKR_LINUX_DIRECT16_ABI2
#if SKR_LINUX_DIRECT16_ABI2 != 1 || !defined(SKR_X64_NATIVE_FIXED_CACHE)
#error "ABI2 requires the fixed native arena"
#endif
#ifdef SKR_LINUX_DIRECT16_VIRT
#include "linux_direct16_virt.h"
#else
#include "linux_direct16_receiver.h"
#endif
_Static_assert(SKR_NATIVE_CODE_BARE_METAL_BASE == SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA &&
               SKR_NATIVE_CODE_BARE_METAL_BYTES == SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES,
               "fixed emitter must match mapped A57 arena");
#endif

#define A57_MIDR_IMPLEMENTER_PART_MASK UINT64_C(0xff00fff0)
#define A57_MIDR_IMPLEMENTER_PART UINT64_C(0x4100d070)
#define A57_CPUECTLR_SMPEN (UINT64_C(1) << 6)
#define A57_EL3_MAIR_WBWA_NC UINT64_C(0x44ff)
#define A57_EL3_TCR_39BIT_WBWA UINT64_C(0x80803519)
_Static_assert(A57_EL3_TCR_39BIT_WBWA == SKR_LD16_TCR_BASE, "shared TCR attributes");
#define A57_EL3_SCTLR_MCI UINT64_C(0x30c51835)

enum {
    SCTLR_M = 1u << 0,
    SCTLR_C = 1u << 2
};

static SkrLinuxDirectCacheMmuTables cache_mmu_tables;

static uint64_t read_sctlr_el3(void) {
    uint64_t value;
    __asm__ volatile("mrs %0, sctlr_el3" : "=r"(value));
    return value;
}

void skr_linux_direct_cache_mmu_progress(
    uint32_t phase, SkrLinuxDirectCacheMmuStatus status,
    const SkrLinuxDirectCacheMmuReadback *readback,
    SkrLinuxDirectProgress *progress) {
    if (!progress) return;
    *progress = (SkrLinuxDirectProgress) {
        .phase = phase,
        .runner_status = (uint32_t)status
    };
    if (!readback) return;
    /* Hardware evidence for phases 17..19 follows the management v3
     * contract: TCR(low32), MAIR(low16), SCTLR(low16), and TTBR0.  SMPEN and
     * MMFR0 remain mandatory checked preconditions with distinct failures. */
    progress->retired = (uint32_t)readback->tcr;
    progress->runner_calls = (uint32_t)readback->mair & UINT16_MAX;
    progress->heartbeat = (uint32_t)readback->sctlr;
    progress->rip = readback->ttbr0;
}

SkrLinuxDirectCacheMmuStatus skr_linux_direct_cache_mmu_prepare(
    uint32_t current_el, SkrLinuxDirectCacheMmuReadback *readback) {
    if (!readback) return SKR_LD_CACHE_MMU_INVALID_LAYOUT;
    *readback = (SkrLinuxDirectCacheMmuReadback) {0};

    /* The physical Switch path is EL3.  EL1/EL2 would also require proving
     * virtualization state outside this runtime, so reject them explicitly. */
    if (current_el != 12) return SKR_LD_CACHE_MMU_UNSUPPORTED_EL;

    __asm__ volatile("mrs %0, midr_el1" : "=r"(readback->midr));
    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(readback->mmfr0));
    if ((readback->midr & A57_MIDR_IMPLEMENTER_PART_MASK) !=
        A57_MIDR_IMPLEMENTER_PART)
        return SKR_LD_CACHE_MMU_UNSUPPORTED_CPU;
    if (((readback->mmfr0 >> 28) & UINT64_C(0xf)) == UINT64_C(0xf))
        return SKR_LD_CACHE_MMU_UNSUPPORTED_GRANULE;

    /* Cortex-A57 requires CPUECTLR_EL1.SMPEN before any instruction-cache or
     * TLB maintenance, even for a single active core.  Preserve every other
     * implementation-defined CPUECTLR bit. */
    __asm__ volatile("mrs %0, S3_1_C15_C2_1"
                     : "=r"(readback->cpuectlr_before));
    const uint64_t cpuectlr =
        readback->cpuectlr_before | A57_CPUECTLR_SMPEN;
    __asm__ volatile("msr S3_1_C15_C2_1, %0\n\tisb"
                     :: "r"(cpuectlr) : "memory");
    __asm__ volatile("mrs %0, S3_1_C15_C2_1"
                     : "=r"(readback->cpuectlr));
    __asm__ volatile("isb" ::: "memory");
    if (!(readback->cpuectlr & A57_CPUECTLR_SMPEN))
        return SKR_LD_CACHE_MMU_SMPEN_FAILED;
    return SKR_LD_CACHE_MMU_OK;
}

#ifdef SKR_LINUX_DIRECT16_ABI2
SkrLinuxDirectCacheMmuStatus skr_linux_direct16_mmu_enable(
    uint32_t current_el, uint8_t *runtime, const SkrLinuxDirect16Inputs *inputs,
#ifndef SKR_LINUX_DIRECT16_VIRT
    Ld16InputManifest *manifest,
#endif
#else
SkrLinuxDirectCacheMmuStatus skr_linux_direct_cache_mmu_enable(
    uint32_t current_el, uint8_t *runtime,
    const SkrLinuxDirectInputs *inputs,
#endif
    SkrLinuxDirectCacheMmuReadback *readback) {
    if (!readback || !runtime || !inputs)
        return SKR_LD_CACHE_MMU_INVALID_LAYOUT;
    if (current_el != 12) return SKR_LD_CACHE_MMU_UNSUPPORTED_EL;
    if (!(readback->cpuectlr & A57_CPUECTLR_SMPEN))
        return SKR_LD_CACHE_MMU_SMPEN_FAILED;

#ifdef SKR_LINUX_DIRECT16_ABI2
#ifdef SKR_LINUX_DIRECT16_VIRT
    SkrLinuxDirectCacheMmuSpan spans[LD16_VIRT_SPANS];
    const size_t span_count = LD16_VIRT_SPANS;
    if (!ld16_virt_spans((uintptr_t)runtime, inputs, spans))
        return SKR_LD_CACHE_MMU_INVALID_LAYOUT;
#else
    SkrLinuxDirectCacheMmuSpan spans[SKR_LD16_MMU_MAX_SPANS];
    const size_t span_count = ld16_decoded_spans(
        (uintptr_t)runtime, inputs, spans, SKR_LD16_MMU_MAX_SPANS);
    Ld16BoardLease lease = {0};
    if (!span_count || !manifest || skr_linux_direct16_platform_owns(&lease) != 1 ||
        !ld16_lease_matches(&lease, inputs, spans, span_count))
        return SKR_LD_CACHE_MMU_INVALID_LAYOUT;
#endif
#else
    const SkrLinuxDirectCacheMmuSpan spans[] = {
        {(uint64_t)(uintptr_t)runtime, SKR_LINUX_DIRECT_RUNTIME_BYTES, 1},
#ifdef SKR_LINUX_DIRECT_NATIVE
        {SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA,
         SKR_LD_CACHE_MMU_PROFILE15_NATIVE_ARENA_BYTES, 1},
#endif
        {(uint64_t)(uintptr_t)inputs->kernel, inputs->kernel_size, 0},
        {(uint64_t)(uintptr_t)inputs->initramfs, inputs->initramfs_size, 0},
        {(uint64_t)(uintptr_t)inputs->guest, inputs->guest_size, 0}
    };
    /* Do not install Normal WBWA over a mailbox-supplied MMIO address. */
#ifdef SKR_LINUX_DIRECT_NATIVE
    if (!skr_linux_direct_cache_mmu_profile15_layout(
#else
    if (!skr_linux_direct_cache_mmu_profile14_layout(
#endif
            spans, sizeof spans / sizeof spans[0]))
        return SKR_LD_CACHE_MMU_INVALID_LAYOUT;

#endif
    readback->sctlr_before = read_sctlr_el3();
    if (readback->sctlr_before & (SCTLR_M | SCTLR_C))
        return SKR_LD_CACHE_MMU_ACTIVE_CONTROL;

    const uint64_t table_address =
        (uint64_t)(uintptr_t)&cache_mmu_tables;
    uint64_t requested_tcr = A57_EL3_TCR_39BIT_WBWA;
#ifdef SKR_LINUX_DIRECT16_ABI2
    if (!skr_linux_direct16_mmu_build(&cache_mmu_tables, table_address, spans,
            span_count, readback->mmfr0, &requested_tcr))
        return SKR_LD_CACHE_MMU_INVALID_LAYOUT;
#else
#ifdef SKR_LINUX_DIRECT_NATIVE
    if (!skr_linux_direct_cache_mmu_build_profile15(
#else
    if (!skr_linux_direct_cache_mmu_build(
#endif
            &cache_mmu_tables, table_address, spans,
            sizeof spans / sizeof spans[0]))
        return SKR_LD_CACHE_MMU_INVALID_LAYOUT;

#endif
    /* Exoboot performs BPMP CLN_INV on staged DRAM and cold-powers/resets the
     * A57 cluster before this handoff.  With SCTLR.M/C clear, uncached stores
     * plus DSB are sufficient.  Range clean here could instead write an
     * unknown stale dirty A57 line over newly staged uncached data. */
    __asm__ volatile("dsb sy" ::: "memory");
    __asm__ volatile("ic iallu\n\tdsb sy\n\tisb" ::: "memory");
    __asm__ volatile("tlbi alle3\n\tdsb sy\n\tisb" ::: "memory");
    __asm__ volatile(
        "msr mair_el3, %0\n\t"
        "msr tcr_el3, %1\n\t"
        "msr ttbr0_el3, %2\n\t"
        "dsb sy\n\t"
        "isb"
        :: "r"(A57_EL3_MAIR_WBWA_NC),
           "r"(requested_tcr), "r"(table_address)
        : "memory");
    __asm__ volatile("msr sctlr_el3, %0\n\tisb"
                     :: "r"(A57_EL3_SCTLR_MCI) : "memory");

    __asm__ volatile("mrs %0, sctlr_el3" : "=r"(readback->sctlr));
    __asm__ volatile("mrs %0, ttbr0_el3" : "=r"(readback->ttbr0));
    __asm__ volatile("mrs %0, tcr_el3" : "=r"(readback->tcr));
    __asm__ volatile("mrs %0, mair_el3" : "=r"(readback->mair));
    __asm__ volatile("dsb sy\n\tisb" ::: "memory");

    if (readback->sctlr != A57_EL3_SCTLR_MCI ||
        readback->ttbr0 != table_address ||
        readback->tcr != requested_tcr ||
        readback->mair != A57_EL3_MAIR_WBWA_NC)
        return SKR_LD_CACHE_MMU_READBACK_FAILED;
#if defined(SKR_LINUX_DIRECT16_ABI2) && !defined(SKR_LINUX_DIRECT16_VIRT)
    *manifest = lease.manifest;
#endif
    return SKR_LD_CACHE_MMU_OK;
}
