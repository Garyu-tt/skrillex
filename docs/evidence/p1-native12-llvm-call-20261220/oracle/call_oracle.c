/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linux x86-64 instruction oracle. Link with the section addresses in run.sh.
 * The first site and callee use the original ELF offsets as virtual addresses.
 * No ELF code is imported or modified. All CALLs have matching RETs. */
#if !defined(__linux__) || !defined(__x86_64__) || defined(__ILP32__)
#error Linux x86-64 required
#endif

#include <cpuid.h>
#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

struct sample {
    uint64_t before_sp, callee_sp, after_sp, pushed_pc;
    uint64_t before_flags, callee_flags, after_flags, guard, callee;
};
_Static_assert(sizeof(struct sample) == 72 && offsetof(struct sample, callee) == 64,
               "probe ABI");

/* RDI is the result pointer, SIL is the flag seed. Only the ADD changes
 * arithmetic flags. Read the guard below the return address before PUSHFQ.
 * The fourth site probes a REX byte followed by legacy 66 on Intel only. */
#define ENTRY(name) \
    ".text\n.globl " #name "\n" #name ":\n" \
    "endbr64\n" \
    "leaq -8(%rsp),%rsp\n" \
    "movq %rsp,0(%rdi)\n" \
    "movabsq $0x13572468abcdef01,%rax\n" \
    "movq %rax,-16(%rsp)\n" \
    "addb $1,%sil\n" \
    "pushfq\npopq 32(%rdi)\n" \
    "jmp " #name "_site\n"
#define SITE(name, bytes) \
    ".globl " #name "_site," #name "_next\n" \
    #name "_site:\n" bytes "\n" #name "_next:\n" \
    "movq %rsp,16(%rdi)\n" \
    "pushfq\npopq 48(%rdi)\n" \
    "leaq 8(%rsp),%rsp\nretq\n"

__asm__(
    ENTRY(exact) ENTRY(single) ENTRY(rex_last) ENTRY(rex_first)
    ".pushsection .probe_sites,\"ax\",@progbits\n"
    SITE(exact, ".byte 0x66,0x66,0x48,0xe8,0xad,0x10,0x5a,0xfc")
    SITE(single, ".byte 0x66,0xe8\n.long probe_target - . - 4")
    SITE(rex_last, ".byte 0x66,0x48,0xe8\n.long probe_target - . - 4")
    SITE(rex_first, ".byte 0x48,0x66,0xe8\n.long probe_target - . - 4")
    ".popsection\n"
    ".pushsection .probe_target,\"ax\",@progbits\n"
    ".globl probe_target\nprobe_target:\n"
    "movq %rsp,8(%rdi)\n"
    "movq (%rsp),%rax\nmovq %rax,24(%rdi)\n"
    "movq -8(%rsp),%rax\nmovq %rax,56(%rdi)\n"
    "leaq probe_target(%rip),%rax\nmovq %rax,64(%rdi)\n"
    "pushfq\npopq 40(%rdi)\nretq\n"
    ".popsection\n"
);

#define DECL(name) \
    extern void name(struct sample *, unsigned); \
    extern const uint8_t name##_site[], name##_next[]
DECL(exact);
DECL(single);
DECL(rex_last);
DECL(rex_first);
extern const uint8_t probe_target[];

struct form {
    const char *name;
    void (*invoke)(struct sample *, unsigned);
    const uint8_t *site, *next;
    size_t size;
};
#define FORM(name, width) {#name, name, name##_site, name##_next, width}
static const struct form cases[] = {
    FORM(exact, 8), FORM(single, 6), FORM(rex_last, 7), FORM(rex_first, 7)
};

static int run_form(const struct form *f)
{
    const uintptr_t start = (uintptr_t)f->site, next = (uintptr_t)f->next;
    int32_t displacement;
    if (next - start != f->size || f->site[f->size - 5] != 0xe8) return 1;
    memcpy(&displacement, f->site + f->size - 4, sizeof displacement);
    if ((int64_t)next + displacement != (int64_t)(uintptr_t)probe_target) return 1;
    for (unsigned i = 0; i < 2; ++i) {
        struct sample s = {0};
        const unsigned seed = i ? 0xff : 0x7f;
        const unsigned expected = i ? 0x55 : 0x890;
        f->invoke(&s, seed);
        const int valid = s.before_sp - s.callee_sp == 8 && s.after_sp == s.before_sp &&
            s.pushed_pc == next && s.callee == (uintptr_t)probe_target &&
            s.guard == UINT64_C(0x13572468abcdef01) &&
            (s.before_flags & 0x8d5) == expected &&
            s.before_flags == s.callee_flags && s.after_flags == s.before_flags;
        printf("form=%s bytes=", f->name);
        for (size_t j = 0; j < f->size; ++j) printf("%02x", f->site[j]);
        printf(" site=%#" PRIxPTR " size=%zu disp=%" PRId32
               " target=%#" PRIx64 " pushed=%#" PRIx64
               " stack_push=%" PRIu64 " stack_restored=%d"
               " flags=%#" PRIx64 "/%#" PRIx64 "/%#" PRIx64 " %s\n",
               start, f->size, displacement, s.callee, s.pushed_pc,
               s.before_sp - s.callee_sp, s.before_sp == s.after_sp,
               s.before_flags, s.callee_flags, s.after_flags, valid ? "PASS" : "FAIL");
        if (!valid) return 1;
    }
    return 0;
}

int main(void)
{
    unsigned a, b, c, d;
    char vendor[13] = {0};
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!__get_cpuid(0, &a, &b, &c, &d)) return 77;
    memcpy(vendor, &b, 4);
    memcpy(vendor + 4, &d, 4);
    memcpy(vendor + 8, &c, 4);
    if (!__get_cpuid(1, &a, &b, &c, &d)) return 77;
    printf("vendor=%s signature=%#x hypervisor=%u\n", vendor, a, c >> 31);
    if (strcmp(vendor, "GenuineIntel") || ((a >> 8) & 15u) != 6) {
        puts("SKIP Intel family 6 oracle only");
        return 77;
    }
    const uint8_t original[] = {0x66,0x66,0x48,0xe8,0xad,0x10,0x5a,0xfc};
    if ((uintptr_t)exact_site != 0x48bf65b || (uintptr_t)probe_target != 0xe60710 ||
        memcmp(exact_site, original, sizeof original)) return 2;
    const struct rlimit zero = {0, 0};
    if (setrlimit(RLIMIT_CORE, &zero)) return 2;
    for (size_t i = 0; i < sizeof cases / sizeof *cases; ++i) {
        pid_t pid = fork();
        if (pid < 0) return 2;
        if (!pid) {
            alarm(3);
            _exit(run_form(&cases[i]));
        }
        int status;
        if (waitpid(pid, &status, 0) != pid) return 2;
        if (!WIFEXITED(status) || WEXITSTATUS(status)) {
            fprintf(stderr, "case=%s unexpected_wait_status=%d\n", cases[i].name, status);
            return 1;
        }
    }
    puts("Intel near CALL oracle PASS cases=8");
    return 0;
}
