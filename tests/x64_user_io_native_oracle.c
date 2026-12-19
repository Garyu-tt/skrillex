/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone AMD64 oracle. Never grant I/O access: both deny-only syscalls
 * must succeed in this very process before any IN/OUT instruction. */
#if defined(__linux__) && defined(__x86_64__)
#include <assert.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/io.h>
#include <ucontext.h>

static volatile sig_atomic_t expected_opcode, expected_word, expected_immediate, faults;

static void denied_io(int signal_number, siginfo_t *info, void *context) {
    (void)info;
    ucontext_t *uc = context;
    const uint8_t *pc = (const uint8_t *)(uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    unsigned n = 0;
    if (signal_number != SIGSEGV || uc->uc_mcontext.gregs[REG_TRAPNO] != 13 ||
        uc->uc_mcontext.gregs[REG_ERR]) _Exit(91);
    if (expected_word && pc[n++] != 0x66) _Exit(92);
    if (pc[n++] != expected_opcode) _Exit(93);
    if (expected_immediate && pc[n++] != 0x80) _Exit(94);
    ++faults;
    uc->uc_mcontext.gregs[REG_RIP] += n;
}

int main(void) {
    errno = 0;
    const int iopl_result = iopl(0), iopl_error = errno;
    if (iopl_result) {
        printf("Native IN/OUT oracle REFUSED before any port opcode: iopl(0) rc=%d errno=%d\n",
               iopl_result, iopl_error);
        return 77;
    }
    errno = 0;
    const int ioperm_result = ioperm(0, 65536, 0), ioperm_error = errno;
    if (ioperm_result) {
        printf("Native IN/OUT oracle REFUSED before any port opcode: ioperm(0,65536,0) rc=%d errno=%d\n",
               ioperm_result, ioperm_error);
        return 77;
    }
    uint64_t flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(flags));
    if (flags & UINT64_C(0x3000)) {
        printf("Native IN/OUT oracle REFUSED before any port opcode: IOPL=%" PRIu64 "\n",
               (flags >> 12) & 3u);
        return 77;
    }
    puts("Native IN/OUT deny-only preflight: iopl(0)=0 ioperm(0,65536,0)=0 RFLAGS.IOPL=0 PASS");
    fflush(stdout);
    struct sigaction action = {.sa_sigaction = denied_io, .sa_flags = SA_SIGINFO}, previous;
    assert(!sigemptyset(&action.sa_mask) && !sigaction(SIGSEGV, &action, &previous));
    const uint64_t initial_a = UINT64_C(0x12589abc76543210);
    const uint64_t initial_d = UINT64_C(0xfedcba9876540cf8);
    for (unsigned immediate = 0; immediate < 2; ++immediate) {
        for (unsigned out = 0; out < 2; ++out) {
            for (unsigned width = 1; width <= 4; width *= 2) {
                uint64_t a = initial_a, d = initial_d;
                expected_word = width == 2;
                expected_immediate = (sig_atomic_t)immediate;
                expected_opcode = (sig_atomic_t)((immediate ? 0xe4 : 0xec) |
                                                (out ? 2 : 0) | (width != 1));
                const sig_atomic_t before = faults;
#define IO_OP(op) __asm__ volatile(op : "+a"(a), "+d"(d) : : "memory")
                if (immediate) {
                    if (out) {
                        if (width == 1) IO_OP("outb %%al,$0x80");
                        else if (width == 2) IO_OP("outw %%ax,$0x80");
                        else IO_OP("outl %%eax,$0x80");
                    } else {
                        if (width == 1) IO_OP("inb $0x80,%%al");
                        else if (width == 2) IO_OP("inw $0x80,%%ax");
                        else IO_OP("inl $0x80,%%eax");
                    }
                } else if (out) {
                    if (width == 1) IO_OP("outb %%al,%%dx");
                    else if (width == 2) IO_OP("outw %%ax,%%dx");
                    else IO_OP("outl %%eax,%%dx");
                } else {
                    if (width == 1) IO_OP("inb %%dx,%%al");
                    else if (width == 2) IO_OP("inw %%dx,%%ax");
                    else IO_OP("inl %%dx,%%eax");
                }
#undef IO_OP
                assert(faults == before + 1 && a == initial_a && d == initial_d);
            }
        }
    }
    assert(!sigaction(SIGSEGV, &previous, NULL));
    assert(faults == 12);
    puts("Native AMD64 denied IN/OUT: cases=12 vector=13 error=0 faulting RIP and operands preserved PASS");
    return 0;
}
#else
#include <stdio.h>
int main(void) {
    puts("Native IN/OUT oracle REFUSED before any port opcode: requires Linux AMD64");
    return 77;
}
#endif
