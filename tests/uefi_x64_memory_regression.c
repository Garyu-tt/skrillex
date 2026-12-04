/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_x64_memory.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t get(const uint8_t *p) {
    uint64_t x=0;
    for (unsigned j=0;j<8;++j) x|=(uint64_t)p[j]<<(j*8);
    return x;
}
static void expect(const uint8_t *p,uint64_t type,uint64_t start,uint64_t n) {
    assert(get(p)==type && get(p+8)==start && !get(p+16));
    assert(get(p+24)==n && get(p+32)==8);
}
int main(void) {
    SkrEfiArena a;
    const uint64_t b=0x1000000, p=SKR_EFI_PAGE_BYTES;
    assert(!skr_efi_arena_init(&a,0,8));
    assert(!skr_efi_arena_init(&a,b+4,8));
    assert(!skr_efi_arena_init(&a,b,SKR_EFI_ARENA_MAX_PAGES+1));
    assert(!skr_efi_arena_init(&a,(UINT64_C(1)<<47)-p,2));
    assert(skr_efi_arena_init(&a,b,8));
    uint8_t map[8*SKR_EFI_DESCRIPTOR_BYTES];
    memset(map,0xa5,sizeof map);
    size_t size=39;
    uint64_t key=9;
    assert(skr_efi_arena_map(&a,map,&size,&key)==SKR_EFI_SMALL && size==40 && key==9 && map[0]==0xa5);
    assert(skr_efi_arena_map(&a,NULL,&size,&key)==SKR_EFI_INVALID);
    assert(!skr_efi_arena_map(&a,map,&size,&key) && key==1);
    expect(map,7,b,8);

    uint64_t mem=b+7*p; /* Top boundary not inclusive of page 7's last byte. */
    assert(!skr_efi_allocate_pages(&a,SKR_EFI_MAX_ADDRESS,2,2,&mem) && mem==b+5*p);
    uint64_t pool=0, pool2=0, fixed=b+7*p;
    assert(!skr_efi_allocate_pool(&a,4,p+1,&pool) && pool==b);
    assert(!skr_efi_allocate_pool(&a,4,p,&pool2) && pool2==b+2*p);
    assert(!skr_efi_allocate_pages(&a,SKR_EFI_ADDRESS,2,1,&fixed) && fixed==b+7*p);
    size=sizeof map;
    assert(!skr_efi_arena_map(&a,map,&size,&key) && key==5 && size==120);
    expect(map,4,b,3);
    expect(map+40,7,b+3*p,2);
    expect(map+80,2,b+5*p,3);

    SkrEfiArena before=a;
    fixed=b+6*p;
    assert(skr_efi_allocate_pages(&a,SKR_EFI_ADDRESS,2,2,&fixed)==SKR_EFI_NOT_FOUND && fixed==b+6*p);
    fixed=b+p-2;
    assert(skr_efi_allocate_pages(&a,SKR_EFI_MAX_ADDRESS,2,1,&fixed)==SKR_EFI_NO_MEMORY && fixed==b+p-2);
    assert(skr_efi_allocate_pages(&a,SKR_EFI_ANY,2,UINT64_MAX,&fixed)==SKR_EFI_NO_MEMORY);
    assert(skr_efi_allocate_pages(&a,SKR_EFI_ANY,7,1,&fixed)==SKR_EFI_INVALID);
    assert(skr_efi_free_pool(&a,pool+p)==SKR_EFI_INVALID);
    assert(skr_efi_free_pages(&a,pool,1)==SKR_EFI_NOT_FOUND);
    assert(skr_efi_free_pages(&a,b+4*p,2)==SKR_EFI_NOT_FOUND);
    assert(!memcmp(&before,&a,sizeof a));

    assert(!skr_efi_free_pool(&a,pool));
    assert(skr_efi_free_pool(&a,pool)==SKR_EFI_INVALID);
    assert(!skr_efi_free_pages(&a,b+6*p,1)); /* Partial free. */
    assert(!skr_efi_free_pool(&a,pool2));
    size=sizeof map;
    assert(!skr_efi_arena_map(&a,map,&size,&key) && key==8 && size==160);
    expect(map,7,b,5);
    expect(map+40,2,b+5*p,1);
    expect(map+80,7,b+6*p,1);
    expect(map+120,2,b+7*p,1);

    mem=UINT64_MAX;
    assert(!skr_efi_allocate_pages(&a,SKR_EFI_MAX_ADDRESS,1,1,&mem) && mem==b+6*p);
    assert(!skr_efi_free_pages(&a,b+5*p,3));
    size=sizeof map;
    assert(!skr_efi_arena_map(&a,map,&size,&key) && key==10 && size==40);
    expect(map,7,b,8);
    puts("PASS: bounded EFI pages, pool, and dynamic memory descriptors");
    return 0;
}
