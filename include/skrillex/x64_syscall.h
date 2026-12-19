/* SPDX-License-Identifier: GPL-2.0-or-later */

#ifndef SKRILLEX_X64_SYSCALL_H
#define SKRILLEX_X64_SYSCALL_H

#include <stdint.h>

#include "skrillex/x64_interrupt.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_X64_MSR_SYSENTER_CS UINT32_C(0x174)
#define SKR_X64_MSR_BIOS_SIGN_ID UINT32_C(0x8b)
#define SKR_X64_MSR_SYSENTER_ESP UINT32_C(0x175)
#define SKR_X64_MSR_SYSENTER_EIP UINT32_C(0x176)

#define SKR_X64_MSR_EFER UINT32_C(0xc0000080)
#define SKR_X64_MSR_STAR UINT32_C(0xc0000081)
#define SKR_X64_MSR_LSTAR UINT32_C(0xc0000082)
#define SKR_X64_MSR_CSTAR UINT32_C(0xc0000083)
#define SKR_X64_MSR_FMASK UINT32_C(0xc0000084)

#define SKR_X64_EFER_SCE (UINT64_C(1) << 0)
#define SKR_X64_EFER_LME (UINT64_C(1) << 8)
#define SKR_X64_EFER_LMA (UINT64_C(1) << 10)
#define SKR_X64_EFER_NXE (UINT64_C(1) << 11)

typedef struct SkrX64SyscallMsrs {
    uint64_t star;
    uint64_t lstar;
    uint64_t fmask;
    unsigned sce;
    uint64_t cstar; /* Stored for guest MSR access, not used by SYSCALL64. */
    uint64_t sysenter_cs;
    uint64_t sysenter_esp;
    uint64_t sysenter_eip; /* Storage only: SYSENTER/SYSEXIT are not implemented. */
} SkrX64SyscallMsrs;

typedef enum SkrX64SyscallStatus {
    SKR_X64_SYSCALL_OK = 0,
    SKR_X64_SYSCALL_DISABLED,
    SKR_X64_SYSCALL_INVALID_TARGET,
    SKR_X64_SYSCALL_INVALID_SELECTORS,
    SKR_X64_SYSCALL_UNKNOWN_MSR,
    SKR_X64_SYSCALL_INVALID_VALUE
} SkrX64SyscallStatus;

/*
 * EFER reads with LME and LMA set and NXE supplied by the prepared MMU.
 * WRMSR ignores LMA and accepts changes to SCE. Writes that change LME or
 * NXE, or set reserved bits, fail.
 */
SkrX64SyscallStatus skr_x64_syscall_read_msr(const SkrX64SyscallMsrs *msrs,
                                            unsigned nx_enabled, uint32_t index,
                                            uint64_t *value);
SkrX64SyscallStatus skr_x64_syscall_write_msr(SkrX64SyscallMsrs *msrs,
                                             unsigned nx_enabled, uint32_t index,
                                             uint64_t value);

/*
 * Transfer registers for 64-bit SYSCALL and SYSRETQ. Both instructions
 * preserve RSP and set selectors with fixed hidden descriptor attributes.
 * SYSCALL saves the supplied next RIP in RCX and saves flags with RF
 * cleared in R11. SYSRETQ checks its RCX target and the flags it would
 * restore against the given mask. A zero mask uses the interrupt module's
 * default. The caller enforces instruction privilege and synchronizes CPU
 * state. Failed operations leave their outputs unchanged.
 */
SkrX64SyscallStatus skr_x64_syscall_enter(const SkrX64SyscallMsrs *msrs,
                                         uint64_t next_rip, uint64_t rflags,
                                         SkrX64InterruptState *arch,
                                         uint64_t *rcx, uint64_t *r11);
SkrX64SyscallStatus skr_x64_syscall_return(const SkrX64SyscallMsrs *msrs,
                                          uint64_t rcx, uint64_t r11,
                                          uint64_t rflags_mask,
                                          SkrX64InterruptState *arch);

#ifdef __cplusplus
}
#endif

#endif
