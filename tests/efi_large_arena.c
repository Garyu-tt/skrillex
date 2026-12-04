/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/efi_pages.h"
#include "skrillex/x64_mmu.h"
#include <assert.h>
#include <stdio.h>

enum { P = 4096, IMAGE = 0x10000, IMAGE_BYTES = 0x28f000, EXTRA = 0x300000,
       ARENA = 0x400000, REQUEST = 8192, COUNT = REQUEST + 16, LEAVES = 17,
       OUTPUT = 0x7000, REQUEST_BASE = 0x410000, END = ARENA + COUNT*P };
_Static_assert((unsigned)COUNT == (unsigned)SKR_EFI_MAX_PAGES, "profile mismatch");
static SkrMachine machine;
static uint8_t low[4*P], second[P], tables[LEAVES*P], services[3*P];
static uint8_t image[IMAGE_BYTES], arena[COUNT*P];
static const SkrX64MmuConfig paging = {
    .cr3=P, .physical_address_bits=48, .write_protect=1, .nx_enabled=1
};

static void put(uint64_t addr, uint64_t value) {
    assert(skr_machine_write_le(&machine,addr,8,value)==SKR_MACHINE_OK);
}
static uint64_t get(uint64_t addr, unsigned width) {
    uint64_t value;
    assert(skr_machine_read_le(&machine,addr,width,&value)==SKR_MACHINE_OK);
    return value;
}
static uint64_t leaf(unsigned i) {
    if (!i) return 4*P;
    return i==1 ? 9*P : EXTRA+(i-2)*P;
}
static void verify_map(SkrEfiPages *pages, unsigned key, int allocated) {
    put(OUTPUT,80);
    assert(!skr_efi_get_memory_map(pages,OUTPUT,OUTPUT+64,OUTPUT+8,OUTPUT+16,OUTPUT+24));
    assert(get(OUTPUT,8)==(allocated ? 80u : 40u) && get(OUTPUT+8,8)==key);
    assert(get(OUTPUT+16,8)==40 && get(OUTPUT+24,4)==1);
    assert(get(OUTPUT+64,4)==7 && get(OUTPUT+72,8)==ARENA);
    assert(get(OUTPUT+88,8)==(allocated ? COUNT-REQUEST : COUNT));
    if (allocated) {
        assert(get(OUTPUT+104,4)==1 && get(OUTPUT+112,8)==REQUEST_BASE);
        assert(get(OUTPUT+128,8)==REQUEST);
    }
}
/* Rejected requests must not partially modify the allocation registry or
 * publish a new map key. Verify both the exact error and the guest output. */
static void reject_exact(SkrEfiPages *pages, uint64_t address, uint64_t count,
                         uint64_t status, unsigned key, int allocated) {
    put(OUTPUT,address);
    assert(skr_efi_allocate_pages(pages,2,1,count,OUTPUT)==status);
    assert(get(OUTPUT,8)==address);
    verify_map(pages,key,allocated);
}
int main(void) {
    const unsigned r=SKR_MACHINE_READ, w=SKR_MACHINE_WRITE, x=SKR_MACHINE_EXECUTE;
    SkrEfiPages pages={0};
    /* Synthetic image reservation: one RX page and read-only/NX remainder. */
    assert(!skr_machine_map_ram(&machine,IMAGE,image,P,r|x));
    assert(!skr_machine_map_ram(&machine,IMAGE+P,image+P,sizeof image-P,r));
    for (unsigned i=0;i<3;++i)
        assert(!skr_machine_map_ram(&machine,(5+i)*P,services+i*P,P,i==0?r:i==1?r|x:r|w));
    assert(!skr_efi_pages_map(&pages,&machine,ARENA,arena,COUNT));
    size_t visible=machine.region_count;
    assert(!skr_machine_map_ram(&machine,P,low,sizeof low,r|w));
    assert(!skr_machine_map_ram(&machine,9*P,second,P,r|w));
    assert(!skr_machine_map_ram(&machine,EXTRA,tables,sizeof tables,r|w));
    put(P,2*P|7); put(2*P,3*P|7);
    for (unsigned i=0;i<2+LEAVES;++i) put(3*P+8*i,leaf(i)|7);
    size_t charged=sizeof low+sizeof second+sizeof tables;
    for (size_t i=0;i<visible;++i) {
        const SkrMachineRegion *region=&machine.regions[i];
        charged+=region->last-region->base+1;
        for (uint64_t a=region->base;a<=region->last;a+=P) {
            uint64_t flags=(region->permissions&w)?7:5;
            if (!(region->permissions&x)) flags|=UINT64_C(1)<<63;
            put(leaf(a/(512*P))+8*((a/P)%512),a|flags);
            for (unsigned access=0;access<3;++access) {
                SkrX64MmuResult walk;
                SkrX64MmuStatus status=skr_x64_mmu_probe(&machine,&paging,a,access,3,&walk);
                if (region->permissions&(1u<<access)) assert(!status && walk.physical_address==a);
                else assert(status==SKR_X64_MMU_PAGE_FAULT);
            }
        }
    }
    assert(charged==36405248);
    const uint64_t holes[]={0,P,4*P,9*P,IMAGE+IMAGE_BYTES,EXTRA,ARENA-1,END};
    for (size_t i=0;i<sizeof holes/sizeof holes[0];++i) {
        SkrX64MmuResult walk;
        assert(skr_x64_mmu_probe(&machine,&paging,holes[i],SKR_X64_MMU_READ,3,&walk)==SKR_X64_MMU_PAGE_FAULT);
        assert(!(walk.page_fault_error&SKR_X64_MMU_PF_PRESENT));
    }
    verify_map(&pages,1,0);
    const uint64_t invalid=UINT64_C(0x8000000000000002);
    const uint64_t not_found=UINT64_C(0x800000000000000e);
    reject_exact(&pages,REQUEST_BASE+1,REQUEST,invalid,1,0);
    reject_exact(&pages,REQUEST_BASE,REQUEST+1,not_found,1,0);
    reject_exact(&pages,END,1,not_found,1,0);
    put(OUTPUT,REQUEST_BASE);
    assert(!skr_efi_allocate_pages(&pages,2,1,REQUEST,OUTPUT) && get(OUTPUT,8)==REQUEST_BASE);
    verify_map(&pages,2,1);
    reject_exact(&pages,REQUEST_BASE,REQUEST,not_found,2,1);
    /* The range starts free but overlaps the first allocated page. */
    reject_exact(&pages,REQUEST_BASE-P,2,not_found,2,1);
    assert(skr_efi_free_pages(&pages,REQUEST_BASE-P,2)==not_found);
    verify_map(&pages,2,1);
    for (size_t i=0;i<(size_t)REQUEST*P;++i) assert(arena[REQUEST_BASE-ARENA+i]==0);
    put(REQUEST_BASE,1); put(END-8,2);
    assert(get(REQUEST_BASE,8)==1 && get(END-8,8)==2);
    assert(!skr_efi_free_pages(&pages,REQUEST_BASE,REQUEST));
    verify_map(&pages,3,0);
    assert(skr_efi_free_pages(&pages,REQUEST_BASE,REQUEST)==not_found);
    verify_map(&pages,3,0);
    puts("8192 exact LoaderCode pages RW/NX, 16 spare, map keys 1/2/3: PASS");
}
