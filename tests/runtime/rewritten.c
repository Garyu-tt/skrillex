/* An interpreted instruction rewritten in place: what was decoded for the old
 * bytes must not be used for the new ones. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

int main(void) {
    uint8_t *code = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (code == MAP_FAILED) return 1;
    static const uint8_t forms[][4] = {
        {0x0f, 0xae, 0x1f, 0xc3},  /* stmxcsr (%rdi); ret */
        {0x0f, 0xae, 0x1e, 0xc3},  /* stmxcsr (%rsi); ret */
        {0x0f, 0xae, 0x16, 0xc3},  /* ldmxcsr (%rsi); ret */
    };
    void (*call)(uint32_t *, uint32_t *) = (void (*)(uint32_t *, uint32_t *))code;
    uint64_t sum = 0;
    for (unsigned round = 0; round < 600; ++round) {
        const unsigned form = round % 3;
        memcpy(code, forms[form], sizeof forms[form]);
        for (unsigned i = 0; i < 50; ++i) {
            uint32_t first = 0x11111111, second = form == 2 ? 0x1f80 | (i & 3u) << 13 : 0x22222222;
            call(&first, &second);
            uint32_t now;
            __asm__ volatile("stmxcsr %0" : "=m"(now));
            sum = sum * 31 + first;
            sum = sum * 31 + second;
            sum = sum * 31 + now;
        }
        const uint32_t reset = 0x1f80;
        __asm__ volatile("ldmxcsr %0" : : "m"(reset));
    }
    printf("rewritten %016llx\n", (unsigned long long)sum);
    return 0;
}
