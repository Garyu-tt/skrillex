/* SPDX-License-Identifier: GPL-3.0-or-later */

#include "skrillex/x64_syscall.h"

#include <assert.h>
#include <stdio.h>

#define FLAG_CF (UINT64_C(1) << 0)
#define FLAG_PF (UINT64_C(1) << 2)
#define FLAG_TF (UINT64_C(1) << 8)
#define FLAG_DF (UINT64_C(1) << 10)
#define FLAG_VM (UINT64_C(1) << 17)
#define FLAG_VIF (UINT64_C(1) << 19)
#define HIGH_CANONICAL UINT64_C(0xffff800000000000)
#define LOW_CANONICAL UINT64_C(0x00007fffffffffff)
#define HIGH_NONCANONICAL UINT64_C(0xffff7fffffffffff)
#define LOW_NONCANONICAL UINT64_C(0x0000800000000000)

static uint64_t star(uint16_t kernel_base, uint16_t user_base) {
    return ((uint64_t)kernel_base << 32) | ((uint64_t)user_base << 48);
}

static SkrX64InterruptState before(void) {
    return (SkrX64InterruptState){
        .rip = 0x400000, .rsp = 0x420003,
        .rflags = SKR_X64_INTERRUPT_RFLAGS_FIXED | SKR_X64_INTERRUPT_RFLAGS_IF | FLAG_CF,
        .cs = 0x23, .ss = 0x1b
    };
}

static void check_state(SkrX64InterruptState actual, SkrX64InterruptState expected) {
    assert(actual.rip == expected.rip && actual.rsp == expected.rsp &&
           actual.rflags == expected.rflags && actual.cs == expected.cs &&
           actual.ss == expected.ss);
}

static void check_msrs(void) {
    SkrX64SyscallMsrs msrs = {0};
    const uint64_t long_mode = SKR_X64_EFER_LME | SKR_X64_EFER_LMA;
    uint64_t value = UINT64_MAX;
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_EFER, &value) == SKR_X64_SYSCALL_OK);
    assert(value == long_mode);
    assert(skr_x64_syscall_write_msr(&msrs, 1, SKR_X64_MSR_EFER,
                                     SKR_X64_EFER_LME | SKR_X64_EFER_NXE |
                                     SKR_X64_EFER_SCE) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_read_msr(&msrs, 1, SKR_X64_MSR_EFER, &value) == SKR_X64_SYSCALL_OK);
    assert(value == (long_mode | SKR_X64_EFER_NXE | SKR_X64_EFER_SCE));
    assert(skr_x64_syscall_write_msr(&msrs, 1, SKR_X64_MSR_EFER,
                                     SKR_X64_EFER_NXE) == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(skr_x64_syscall_write_msr(&msrs, 1, SKR_X64_MSR_EFER,
                                     long_mode) == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(skr_x64_syscall_write_msr(&msrs, 1, SKR_X64_MSR_EFER,
                                     long_mode | SKR_X64_EFER_NXE | FLAG_TF |
                                     (UINT64_C(1) << 12)) == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(msrs.sce == 1);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_EFER,
                                     long_mode) == SKR_X64_SYSCALL_OK);
    assert(msrs.sce == 0);

    const uint64_t selectors = star(8, 0x13);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_STAR, selectors) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_STAR,
                                     selectors | 1) == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_STAR, &value) == SKR_X64_SYSCALL_OK);
    assert(value == selectors);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_LSTAR,
                                     LOW_CANONICAL) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_LSTAR,
                                     HIGH_CANONICAL) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_LSTAR,
                                     LOW_NONCANONICAL) == SKR_X64_SYSCALL_INVALID_TARGET);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_LSTAR,
                                     HIGH_NONCANONICAL) == SKR_X64_SYSCALL_INVALID_TARGET);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_LSTAR, &value) == SKR_X64_SYSCALL_OK);
    assert(value == HIGH_CANONICAL);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_CSTAR, &value) == SKR_X64_SYSCALL_OK);
    assert(value == 0);
    const uint64_t cstar = UINT64_C(0xffffffff81002330);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_CSTAR, cstar) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_CSTAR,
                                     LOW_NONCANONICAL) == SKR_X64_SYSCALL_INVALID_TARGET);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_CSTAR,
                                     HIGH_NONCANONICAL) == SKR_X64_SYSCALL_INVALID_TARGET);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_CSTAR, &value) == SKR_X64_SYSCALL_OK);
    assert(value == cstar && msrs.lstar == HIGH_CANONICAL);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_FMASK, UINT32_MAX) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_FMASK,
                                     UINT64_C(1) << 32) == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_FMASK, &value) == SKR_X64_SYSCALL_OK);
    assert(value == UINT32_MAX);

    assert(skr_x64_syscall_write_msr(&msrs, 0, UINT32_MAX, 0) == SKR_X64_SYSCALL_UNKNOWN_MSR);
    assert(skr_x64_syscall_read_msr(&msrs, 0, UINT32_MAX, &value) == SKR_X64_SYSCALL_UNKNOWN_MSR);
    assert(value == UINT32_MAX && msrs.star == selectors && msrs.lstar == HIGH_CANONICAL &&
           msrs.fmask == UINT32_MAX && msrs.sce == 0);
}

static void check_sysenter_msrs(void) {
    SkrX64SyscallMsrs msrs = {0};
    uint64_t value = UINT64_MAX;
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_CS, &value) == SKR_X64_SYSCALL_OK);
    assert(value == 0);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_CS,
                                     UINT64_C(0x100000010)) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_CS, &value) == SKR_X64_SYSCALL_OK);
    assert(value == 0x10);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_ESP,
                                     HIGH_CANONICAL) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_EIP,
                                     LOW_CANONICAL) == SKR_X64_SYSCALL_OK);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_ESP,
                                     HIGH_NONCANONICAL) == SKR_X64_SYSCALL_INVALID_TARGET);
    assert(skr_x64_syscall_write_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_EIP,
                                     LOW_NONCANONICAL) == SKR_X64_SYSCALL_INVALID_TARGET);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_ESP, &value) == SKR_X64_SYSCALL_OK);
    assert(value == HIGH_CANONICAL);
    assert(skr_x64_syscall_read_msr(&msrs, 0, SKR_X64_MSR_SYSENTER_EIP, &value) == SKR_X64_SYSCALL_OK);
    assert(value == LOW_CANONICAL && msrs.lstar == 0 && msrs.cstar == 0 && msrs.sce == 0);
}

static void check_transfer(void) {
    const uint64_t fixed = SKR_X64_INTERRUPT_RFLAGS_FIXED;
    const uint64_t rf = SKR_X64_INTERRUPT_RFLAGS_RF;
    const SkrX64SyscallMsrs msrs = {
        .star = star(8, 0x13), .lstar = HIGH_CANONICAL, .sce = 1, .cstar = 0x410000,
        .fmask = fixed | FLAG_TF | FLAG_DF | SKR_X64_INTERRUPT_RFLAGS_IF
    };
    SkrX64InterruptState initial = before();
    initial.rflags |= FLAG_TF | FLAG_DF | FLAG_PF | rf;
    /* A register-only transition leaves even a noncanonical RSP untouched. */
    initial.rsp = HIGH_NONCANONICAL;
    SkrX64InterruptState arch = initial;
    uint64_t rcx = 0, r11 = 0;
    assert(skr_x64_syscall_enter(&msrs, initial.rip + 2, initial.rflags, &arch,
                                 &rcx, &r11) == SKR_X64_SYSCALL_OK);
    assert(arch.rip == HIGH_CANONICAL && arch.rsp == initial.rsp &&
           arch.rflags == (fixed | FLAG_CF | FLAG_PF) && arch.cs == 8 && arch.ss == 16);
    assert(rcx == initial.rip + 2 && r11 == (initial.rflags & ~rf));
    const uint64_t reserved = UINT64_C(0x8000000000000008);
    assert(skr_x64_syscall_return(&msrs, rcx, (r11 & ~fixed) | rf | FLAG_VM | reserved,
                                  0, &arch) == SKR_X64_SYSCALL_OK);
    initial.rip += 2;
    initial.rflags &= ~rf;
    check_state(arch, initial);

    /* The next RIP is copied to RCX. SYSRETQ checks its own target. */
    assert(skr_x64_syscall_enter(&msrs, LOW_NONCANONICAL, fixed, &arch,
                                 &rcx, &r11) == SKR_X64_SYSCALL_OK);
    const SkrX64InterruptState kernel = arch;
    assert(rcx == LOW_NONCANONICAL);
    assert(skr_x64_syscall_return(&msrs, rcx, r11, 0, &arch) == SKR_X64_SYSCALL_INVALID_TARGET);
    check_state(arch, kernel);
    assert(skr_x64_syscall_return(&msrs, HIGH_CANONICAL, r11, 0, &arch) == SKR_X64_SYSCALL_OK);
    assert(arch.rip == HIGH_CANONICAL);
}

static void check_failed_transfers(void) {
    const uint64_t flags = SKR_X64_INTERRUPT_RFLAGS_FIXED | FLAG_CF;
    const SkrX64InterruptState initial = before();
    SkrX64InterruptState arch = initial;
    SkrX64SyscallMsrs msrs = {.star = star(8, 0x13), .lstar = 0x430000};
    uint64_t rcx = 0x111, r11 = 0x222;
    assert(skr_x64_syscall_enter(&msrs, 0, flags, &arch, &rcx, &r11) == SKR_X64_SYSCALL_DISABLED);
    assert(skr_x64_syscall_return(&msrs, 0, flags, 0, &arch) == SKR_X64_SYSCALL_DISABLED);
    msrs.sce = 1;
    msrs.lstar = HIGH_NONCANONICAL;
    assert(skr_x64_syscall_enter(&msrs, 0, flags, &arch, &rcx, &r11) ==
           SKR_X64_SYSCALL_INVALID_TARGET);
    msrs.lstar = 0x430000;
    const uint16_t kernel_bases[] = {0, 0x0b, 0x0c, 0xfff8};
    for (unsigned i = 0; i < sizeof kernel_bases / sizeof kernel_bases[0]; ++i) {
        msrs.star = star(kernel_bases[i], 0x13);
        assert(skr_x64_syscall_enter(&msrs, 0, flags, &arch, &rcx, &r11) ==
               SKR_X64_SYSCALL_INVALID_SELECTORS);
        assert(rcx == 0x111 && r11 == 0x222);
        check_state(arch, initial);
    }

    const uint16_t user_bases[] = {0x14, 0xfff0, 0xfff8};
    for (unsigned i = 0; i < sizeof user_bases / sizeof user_bases[0]; ++i) {
        msrs.star = star(8, user_bases[i]);
        assert(skr_x64_syscall_return(&msrs, LOW_CANONICAL, flags, 0, &arch) ==
               SKR_X64_SYSCALL_INVALID_SELECTORS);
        check_state(arch, initial);
    }

    msrs.star = star(0xfff0, 0xffea);
    assert(skr_x64_syscall_enter(&msrs, 0, 0, &arch, &rcx, &r11) == SKR_X64_SYSCALL_INVALID_VALUE);
    assert(skr_x64_syscall_enter(&msrs, 0, flags | FLAG_VM, &arch, &rcx, &r11) ==
           SKR_X64_SYSCALL_INVALID_VALUE);
    assert(rcx == 0x111 && r11 == 0x222);
    check_state(arch, initial);
    assert(skr_x64_syscall_enter(&msrs, 0, flags, &arch, &rcx, &r11) == SKR_X64_SYSCALL_OK);
    assert(arch.cs == 0xfff0 && arch.ss == 0xfff8);
    const SkrX64InterruptState kernel = arch;
    assert(skr_x64_syscall_return(&msrs, LOW_CANONICAL, flags | FLAG_TF, flags, &arch) ==
           SKR_X64_SYSCALL_INVALID_VALUE);
    assert(skr_x64_syscall_return(&msrs, LOW_CANONICAL, flags | FLAG_VIF, 0, &arch) ==
           SKR_X64_SYSCALL_INVALID_VALUE);
    assert(skr_x64_syscall_return(&msrs, LOW_CANONICAL, flags, FLAG_CF, &arch) ==
           SKR_X64_SYSCALL_INVALID_VALUE);
    check_state(arch, kernel);
    assert(skr_x64_syscall_return(&msrs, LOW_CANONICAL, flags, flags, &arch) == SKR_X64_SYSCALL_OK);
    assert(arch.rip == LOW_CANONICAL && arch.cs == 0xfffb && arch.ss == 0xfff3);
}

static void check_address_msr_canonical_matrix(void) {
    const uint32_t indices[] = {
        SKR_X64_MSR_LSTAR, SKR_X64_MSR_CSTAR,
        SKR_X64_MSR_SYSENTER_ESP, SKR_X64_MSR_SYSENTER_EIP
    };
    const uint64_t initial[] = {0x1100, 0x2200, 0x3300, 0x4400};
    /* Independently enumerate bit 47 and every possible upper 16-bit word. */
    for (unsigned target = 0; target < 4; ++target) {
        for (uint32_t upper = 0; upper <= UINT16_MAX; ++upper) {
            for (unsigned sign = 0; sign < 2; ++sign) {
                const uint64_t address = ((uint64_t)upper << 48) |
                    ((uint64_t)sign << 47) | UINT64_C(0x123456789abc);
                const int valid = upper == (sign ? UINT16_MAX : 0);
                SkrX64SyscallMsrs msrs = {
                    .lstar = initial[0], .cstar = initial[1],
                    .sysenter_esp = initial[2], .sysenter_eip = initial[3],
                    .star = UINT64_C(0x13000800000000), .fmask = 0x202,
                    .sce = 1, .sysenter_cs = 0x10
                };
                const SkrX64SyscallStatus status = skr_x64_syscall_write_msr(
                    &msrs, 1, indices[target], address);
                assert(status == (valid ? SKR_X64_SYSCALL_OK : SKR_X64_SYSCALL_INVALID_TARGET));
                for (unsigned i = 0; i < 4; ++i) {
                    uint64_t value = UINT64_MAX;
                    assert(skr_x64_syscall_read_msr(&msrs, 1, indices[i], &value) ==
                           SKR_X64_SYSCALL_OK);
                    assert(value == (valid && i == target ? address : initial[i]));
                }
                assert(msrs.star == UINT64_C(0x13000800000000) && msrs.fmask == 0x202 &&
                       msrs.sce == 1 && msrs.sysenter_cs == 0x10);
            }
        }
    }
}

int main(void) {
    check_address_msr_canonical_matrix();
    check_msrs();
    check_sysenter_msrs();
    check_transfer();
    check_failed_transfers();
    puts("AMD64 long-mode syscall MSRs, SYSCALL and SYSRETQ: PASS");
    return 0;
}
