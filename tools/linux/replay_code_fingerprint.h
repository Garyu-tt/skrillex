/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_REPLAY_CODE_FINGERPRINT_H
#define SKR_LINUX_REPLAY_CODE_FINGERPRINT_H

#include "skrillex/x64_run.h"
#include "../../source/linux_direct_sha256.h"
#include <inttypes.h>
#include <stdio.h>

/* Explicit post-stop diagnostic: hash at most 15 consecutive executable RAM
 * bytes at final RIP, stopping at the first unavailable byte or address wrap.
 * This is a fixed code window, not a decoded instruction length. Probes never
 * set A/D bits or invoke MMIO. The caller retains the original stop/fault state;
 * this helper neither reads operand registers nor prints any source bytes. */
static inline void replay_report_code_fingerprint(FILE *out, SkrX64RunStatus status,
        const SkrMachine *machine, const SkrX64MmuConfig *paging,
        const SkrX64SystemState *state) {
    if (!out || !machine || !paging || !state ||
        status != SKR_X64_RUN_UNSUPPORTED_GUEST) return;
    SkrX64MmuConfig active = *paging;
    if (state->cr3_loaded) active.cr3 = state->cr3;
    if (state->cr4_loaded) active.cr4 = state->cr4;
    if (state->mmu_controls_loaded) {
        active.nx_enabled = state->nx_enabled;
        active.write_protect = state->write_protect;
        active.cr0_extra_flags = state->cr0_extra_flags;
    }
    const unsigned cpl = (state->segments_loaded ? state->cs : 16u) & 3u;
    uint8_t bytes[15];
    unsigned length = 0;
    for (; length < sizeof bytes && state->rip <= UINT64_MAX - length; ++length) {
        SkrX64MmuResult probe;
        const uint8_t *byte;
        if (skr_x64_mmu_probe(machine, &active, state->rip + length,
                SKR_X64_MMU_EXECUTE, cpl, &probe) != SKR_X64_MMU_OK ||
            skr_machine_ram_span(machine, probe.physical_address, 1,
                SKR_MACHINE_READ | SKR_MACHINE_EXECUTE, &byte) != SKR_MACHINE_OK)
            break;
        bytes[length] = *byte;
    }
    fprintf(out, "guest-code-fingerprint version=1 rip=%016" PRIx64
                 " window=15 length=%u complete=%u sha256=",
            state->rip, length, (unsigned)(length == sizeof bytes));
    if (length) {
        uint32_t words[8];
        sha256(bytes, length, words);
        for (unsigned i = 0; i < 8; ++i) fprintf(out, "%08" PRIx32, words[i]);
    } else {
        fputs("unavailable", out);
    }
    fputc('\n', out);
}

#endif
