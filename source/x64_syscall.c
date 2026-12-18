/* SPDX-License-Identifier: GPL-2.0-or-later */

#include "skrillex/x64_syscall.h"

enum {
    SELECTOR_RPL = 3u,
    SELECTOR_TI = 4u,
    SELECTOR_STRIDE = 8u
};

static int canonical48(uint64_t address) {
    const uint64_t sign_extension = address >> 47;
    return sign_extension == 0 || sign_extension == UINT64_C(0x1ffff);
}

static int valid_selector(unsigned selector, unsigned rpl) {
    return selector >= SELECTOR_STRIDE && selector <= UINT16_MAX &&
           !(selector & SELECTOR_TI) && (selector & SELECTOR_RPL) == rpl;
}

static uint64_t fixed_efer(unsigned nx_enabled) {
    return SKR_X64_EFER_LME | SKR_X64_EFER_LMA |
           (nx_enabled ? SKR_X64_EFER_NXE : 0);
}

SkrX64SyscallStatus skr_x64_syscall_read_msr(const SkrX64SyscallMsrs *msrs,
                                            unsigned nx_enabled, uint32_t index,
                                            uint64_t *value) {
    if (!msrs || !value) return SKR_X64_SYSCALL_INVALID_VALUE;
    switch (index) {
    case SKR_X64_MSR_BIOS_SIGN_ID:
        /* Fixed virtual CPU, no loadable microcode: CPUID.1 latches revision
         * zero. The initial/cleared value is also zero, so no extra state is
         * required for the architectural clear -> CPUID -> read sequence. */
        *value = 0;
        break;
    case SKR_X64_MSR_SYSENTER_CS:
        *value = msrs->sysenter_cs;
        break;
    case SKR_X64_MSR_SYSENTER_ESP:
        *value = msrs->sysenter_esp;
        break;
    case SKR_X64_MSR_SYSENTER_EIP:
        *value = msrs->sysenter_eip;
        break;
    case SKR_X64_MSR_EFER:
        *value = fixed_efer(nx_enabled) | (msrs->sce ? SKR_X64_EFER_SCE : 0);
        break;
    case SKR_X64_MSR_STAR:
        *value = msrs->star;
        break;
    case SKR_X64_MSR_LSTAR:
        *value = msrs->lstar;
        break;
    case SKR_X64_MSR_CSTAR:
        *value = msrs->cstar;
        break;
    case SKR_X64_MSR_FMASK:
        *value = msrs->fmask;
        break;
    default:
        return SKR_X64_SYSCALL_UNKNOWN_MSR;
    }
    return SKR_X64_SYSCALL_OK;
}

SkrX64SyscallStatus skr_x64_syscall_write_msr(SkrX64SyscallMsrs *msrs,
                                             unsigned nx_enabled, uint32_t index,
                                             uint64_t value) {
    if (!msrs) return SKR_X64_SYSCALL_INVALID_VALUE;
    switch (index) {
    case SKR_X64_MSR_BIOS_SIGN_ID:
        /* Only the zero clear operation is supported; reserved/signature
         * bits cannot be used to manufacture a virtual microcode revision. */
        if (value) return SKR_X64_SYSCALL_INVALID_VALUE;
        break;
    case SKR_X64_MSR_SYSENTER_CS:
        msrs->sysenter_cs = value & UINT16_MAX;
        break;
    case SKR_X64_MSR_SYSENTER_ESP:
        if (!canonical48(value)) return SKR_X64_SYSCALL_INVALID_TARGET;
        msrs->sysenter_esp = value;
        break;
    case SKR_X64_MSR_SYSENTER_EIP:
        if (!canonical48(value)) return SKR_X64_SYSCALL_INVALID_TARGET;
        msrs->sysenter_eip = value;
        break;
    case SKR_X64_MSR_EFER: {
        /* LMA is read-only. LME and NXE are fixed by the prepared profile. */
        const uint64_t ignored = SKR_X64_EFER_LMA | SKR_X64_EFER_SCE;
        if ((value & ~ignored) != (fixed_efer(nx_enabled) & ~ignored))
            return SKR_X64_SYSCALL_INVALID_VALUE;
        msrs->sce = (value & SKR_X64_EFER_SCE) != 0;
        break;
    }
    case SKR_X64_MSR_STAR:
        if (value & UINT32_MAX) return SKR_X64_SYSCALL_INVALID_VALUE;
        msrs->star = value;
        break;
    case SKR_X64_MSR_LSTAR:
        if (!canonical48(value)) return SKR_X64_SYSCALL_INVALID_TARGET;
        msrs->lstar = value;
        break;
    case SKR_X64_MSR_CSTAR:
        if (!canonical48(value)) return SKR_X64_SYSCALL_INVALID_TARGET;
        msrs->cstar = value;
        break;
    case SKR_X64_MSR_FMASK:
        if (value >> 32) return SKR_X64_SYSCALL_INVALID_VALUE;
        msrs->fmask = value;
        break;
    default:
        return SKR_X64_SYSCALL_UNKNOWN_MSR;
    }
    return SKR_X64_SYSCALL_OK;
}

SkrX64SyscallStatus skr_x64_syscall_enter(const SkrX64SyscallMsrs *msrs,
                                         uint64_t next_rip, uint64_t rflags,
                                         SkrX64InterruptState *arch,
                                         uint64_t *rcx, uint64_t *r11) {
    if (!msrs || !arch || !rcx || !r11 || rcx == r11)
        return SKR_X64_SYSCALL_INVALID_VALUE;
    if (!msrs->sce) return SKR_X64_SYSCALL_DISABLED;
    if (!canonical48(msrs->lstar)) return SKR_X64_SYSCALL_INVALID_TARGET;
    const unsigned kernel_base = (uint16_t)(msrs->star >> 32);
    const unsigned cs = kernel_base & ~(unsigned)SELECTOR_RPL;
    const unsigned ss = kernel_base + SELECTOR_STRIDE;
    if (!valid_selector(cs, 0) || !valid_selector(ss, 0))
        return SKR_X64_SYSCALL_INVALID_SELECTORS;
    if (!(rflags & SKR_X64_INTERRUPT_RFLAGS_FIXED) ||
        (rflags & ~SKR_X64_INTERRUPT_RFLAGS_MASK))
        return SKR_X64_SYSCALL_INVALID_VALUE;

    /* RF is cleared after the instruction-breakpoint check, before saving flags. */
    const uint64_t saved_flags = rflags & ~SKR_X64_INTERRUPT_RFLAGS_RF;
    arch->rip = msrs->lstar;
    arch->rflags = (saved_flags & ~msrs->fmask) | SKR_X64_INTERRUPT_RFLAGS_FIXED;
    arch->cs = (uint16_t)cs;
    arch->ss = (uint16_t)ss;
    *rcx = next_rip;
    *r11 = saved_flags;
    return SKR_X64_SYSCALL_OK;
}

SkrX64SyscallStatus skr_x64_syscall_return(const SkrX64SyscallMsrs *msrs,
                                          uint64_t rcx, uint64_t r11,
                                          uint64_t rflags_mask,
                                          SkrX64InterruptState *arch) {
    if (!msrs || !arch) return SKR_X64_SYSCALL_INVALID_VALUE;
    if (!msrs->sce) return SKR_X64_SYSCALL_DISABLED;
    if (!canonical48(rcx)) return SKR_X64_SYSCALL_INVALID_TARGET;
    const unsigned user_base = (uint16_t)(msrs->star >> 48);
    const unsigned cs = (user_base + 2 * SELECTOR_STRIDE) | SELECTOR_RPL;
    const unsigned ss = (user_base + SELECTOR_STRIDE) | SELECTOR_RPL;
    if (!valid_selector(cs, 3) || !valid_selector(ss, 3))
        return SKR_X64_SYSCALL_INVALID_SELECTORS;

    /* SYSRETQ clears RF, VM and reserved bits and sets the fixed bit. */
    const uint64_t flags = (r11 & UINT64_C(0x3c7fd7)) | SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t mask = rflags_mask ? rflags_mask : SKR_X64_INTERRUPT_RFLAGS_MASK;
    if (!(mask & SKR_X64_INTERRUPT_RFLAGS_FIXED) ||
        (mask & ~SKR_X64_INTERRUPT_RFLAGS_MASK) || (flags & ~mask))
        return SKR_X64_SYSCALL_INVALID_VALUE;

    arch->rip = rcx;
    arch->rflags = flags;
    arch->cs = (uint16_t)cs;
    arch->ss = (uint16_t)ss;
    return SKR_X64_SYSCALL_OK;
}
