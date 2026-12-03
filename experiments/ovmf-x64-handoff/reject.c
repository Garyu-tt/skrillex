#include "skrillex/x64_mmu.h"
#include "skrillex/x64_cpuid.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum Gate { MISSING_FEATURE, INVALID_MODE, PAGE_FAULT, OTHER_WALK_FAILURE, MAPPED };

/* Read-only preflight for the three outstanding CR4 feature families. */
static enum Gate classify(const SkrMachine *machine, const SkrX64MmuConfig *base,
                          uint64_t requested, uint64_t linear,
                          uint32_t *missing, SkrX64MmuResult *walk) {
    SkrX64MmuConfig staged = *base;
    uint32_t required = 0;
    if (requested & (1u << 6)) required |= 1u << 7;    /* MCE */
    if (requested & (1u << 9)) required |= 1u << 24;   /* FXSR */
    if (requested & (1u << 10)) required |= 1u << 25;  /* SSE */
    *missing = required & ~skr_x64_cpuid(base, 1, 0).edx;
    if (*missing) return MISSING_FEATURE;
    if (skr_x64_mmu_load_cr4(&staged, requested) != SKR_X64_MMU_OK)
        return INVALID_MODE;
    SkrX64MmuStatus status = skr_x64_mmu_probe(machine, &staged, linear,
                                               SKR_X64_MMU_EXECUTE, 0, walk);
    if (status == SKR_X64_MMU_PAGE_FAULT) return PAGE_FAULT;
    return status == SKR_X64_MMU_OK ? MAPPED : OTHER_WALK_FAILURE;
}

int main(int argc, char **argv) {
    static unsigned char backing[0x6000], before[sizeof backing];
    assert(argc == 4);
    assert(fread(backing, 1, sizeof backing, stdin) == sizeof backing);
    assert(getchar() == EOF);
    memcpy(before, backing, sizeof before);
    SkrMachine machine = {0};
    assert(skr_machine_map_ram(&machine, 0x800000, backing, sizeof backing,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    SkrX64MmuConfig published = {.physical_address_bits = 36};
    unsigned char original[sizeof published];
    memcpy(original, &published, sizeof published);
    SkrX64MmuConfig candidate = published;
    assert(skr_x64_mmu_load_cr0(&candidate, strtoull(argv[1], NULL, 16)) == SKR_X64_MMU_OK);
    assert(skr_x64_mmu_load_cr3(&candidate, strtoull(argv[2], NULL, 16)) == SKR_X64_MMU_OK);
    unsigned char staged[sizeof candidate];
    memcpy(staged, &candidate, sizeof candidate);
    uint64_t cr4 = strtoull(argv[3], NULL, 16);
    uint32_t missing;
    SkrX64MmuResult diagnostic = {0};
    assert(cr4 == 0x660);
    assert(classify(&machine, &candidate, cr4, 0xfffff773, &missing, &diagnostic)
           == MISSING_FEATURE && missing == 0x03000080);
    /* A separate, already supported translation-only fixture uses the same table bytes. */
    SkrX64MmuConfig probe = {.cr3=candidate.cr3, .physical_address_bits=36,
                             .cr4=SKR_X64_CR4_PAE};
    assert(classify(&machine, &probe, probe.cr4, 0xfffff773, &missing, &diagnostic)
           == MAPPED && !missing && diagnostic.physical_address == 0xfffff773);
    assert(classify(&machine, &probe, probe.cr4, UINT64_C(0x100000000),
                    &missing, &diagnostic) == PAGE_FAULT && !missing);
    assert(diagnostic.table_address == 0x801020 && diagnostic.page_fault_error == 0);
    puts("checkpoint: MISSING_FEATURE CPUID.1:EDX=0x03000080");
    puts("independent map probe: RIP mapped; 4 GiB PAGE_FAULT at PDPTE 0x801020");
    SkrX64MmuStatus status = skr_x64_mmu_load_cr4(&candidate, cr4);
    if (status == SKR_X64_MMU_OK) published = candidate;
    assert(status == SKR_X64_MMU_INVALID_CONFIG);
    assert(memcmp(staged, &candidate, sizeof candidate) == 0);
    candidate.cr4 = cr4; /* Exercise the walker guard on the exact rejected input. */
    SkrX64MmuResult result;
    assert(skr_x64_mmu_touch(&machine, &candidate, 0xfffff773, SKR_X64_MMU_EXECUTE,
                             0, &result) == SKR_X64_MMU_INVALID_CONFIG);
    assert(memcmp(original, &published, sizeof published) == 0);
    assert(memcmp(before, backing, sizeof backing) == 0);
    puts("load_cr4 and touch: INVALID_CONFIG; unpublished; 24576 backing bytes unchanged");
}
