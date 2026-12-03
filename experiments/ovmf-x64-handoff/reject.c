#include "skrillex/x64_mmu.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
