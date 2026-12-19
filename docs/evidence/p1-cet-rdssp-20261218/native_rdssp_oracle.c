/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Execute the original instruction class on the host without changing CET. */
#define _GNU_SOURCE
#include <assert.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#ifdef __x86_64__
#include <cpuid.h>

int main(void) {
    const struct rlimit zero = {0,0};
    assert(!setrlimit(RLIMIT_CORE, &zero));
    uint32_t eax=0, ebx=0, ecx=0, edx=0;
    (void)__get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx);
    uint64_t probe = UINT64_C(0xdeadbeef11223344);
    __asm__ volatile(".byte 0xf3,0x48,0x0f,0x1e,0xc8" : "+a"(probe));
    if (probe != UINT64_C(0xdeadbeef11223344)) {
        puts("{\"status\":\"SKIP\",\"reason\":\"host shadow stack active\"}");
        return 77;
    }
    uint64_t original_flags;
    __asm__ volatile("pushfq; popq %0" : "=r"(original_flags));
    uint8_t *page = mmap(NULL, 4096, PROT_READ|PROT_WRITE,
                         MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    assert(page != MAP_FAILED);
    typedef void (*Oracle)(uint64_t, uint64_t *, uint64_t);
    Oracle execute;
    _Static_assert(sizeof execute == sizeof page, "AMD64 function pointer size");
    memcpy(&execute, &page, sizeof execute);
    const uint64_t values[] = {0,1,UINT64_MAX,UINT64_C(0xdeadbeef11223344)};
    const uint64_t mask = UINT64_C(0xcd5);
    unsigned cases = 0;
    for (unsigned prefix = 0; prefix <= 16; ++prefix) {
        unsigned rex = prefix ? 0x40 + prefix - 1 : 0;
        uint8_t code[64]; size_t n = 0;
        /* ENDBR64; save original RFLAGS in r11; install supplied flags. */
        const uint8_t begin[] = {0xf3,0x0f,0x1e,0xfa,0x9c,0x41,0x5b,0x52,0x9d};
        memcpy(code+n, begin, sizeof begin); n += sizeof begin;
        code[n++] = (rex & 1u) ? 0x49 : 0x48;
        code[n++] = 0x89; code[n++] = 0xf8; /* mov r8/rax,rdi */
        code[n++] = 0xf3;
        if (rex) code[n++] = (uint8_t)rex;
        code[n++] = 0x0f; code[n++] = 0x1e; code[n++] = 0xc8;
        code[n++] = (rex & 1u) ? 0x4c : 0x48;
        code[n++] = 0x89; code[n++] = 0x06; /* mov [rsi],r8/rax */
        const uint8_t end[] = {0x9c,0x58,0x48,0x89,0x46,0x08,0x41,0x53,0x9d,0xc3};
        memcpy(code+n, end, sizeof end); n += sizeof end;
        assert(!mprotect(page,4096,PROT_READ|PROT_WRITE));
        memcpy(page,code,n);
        assert(!mprotect(page,4096,PROT_READ|PROT_EXEC));
        for (unsigned flags = 0; flags < 2; ++flags) {
            uint64_t wanted = (original_flags & ~mask) | (flags ? mask : 0);
            for (size_t value = 0; value < sizeof values / sizeof values[0]; ++value) {
                uint64_t observed[2] = {UINT64_MAX,UINT64_MAX};
                execute(values[value], observed, wanted);
                assert(observed[0] == values[value]);
                assert((observed[1] & mask) == (wanted & mask));
                ++cases;
            }
        }
    }
    assert(cases == 136 && !munmap(page,4096));
    printf("{\"status\":\"PASS\",\"native_instruction_cases\":%u,"
           "\"host_cpuid_7_ecx\":\"%08" PRIx32 "\",\"host_cpuid_7_edx\":\"%08" PRIx32 "\","
           "\"cet_disabled_probe\":true,\"entire_r32_high_half_preserved\":true,"
           "\"rflags_preserved\":true,\"host_cet_configuration_changed\":false}\n",
           cases,ecx,edx);
    return 0;
}
#else
int main(void) { return 77; }
#endif
