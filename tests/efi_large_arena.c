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
static void assert_descriptor(uint64_t addr, uint32_t type, uint64_t base, uint64_t count) {
    assert(get(addr,4)==type && get(addr+4,4)==0);
    assert(get(addr+8,8)==base && get(addr+16,8)==0);
    assert(get(addr+24,8)==count && get(addr+32,8)==0);
}
static void assert_map(unsigned key, int allocated) {
    assert(get(OUTPUT,8)==(allocated ? 80u : 40u) && get(OUTPUT+8,8)==key);
    assert(get(OUTPUT+16,8)==40 && get(OUTPUT+24,4)==1);
    assert_descriptor(OUTPUT+64,7,ARENA,allocated ? COUNT-REQUEST : COUNT);
    if (allocated) assert_descriptor(OUTPUT+104,1,REQUEST_BASE,REQUEST);
}
static void verify_map(SkrEfiPages *pages, unsigned key, int allocated) {
    put(OUTPUT,allocated ? 80u : 40u);
    assert(!skr_efi_get_memory_map(pages,OUTPUT,OUTPUT+64,OUTPUT+8,OUTPUT+16,OUTPUT+24));
    assert_map(key,allocated);
}
/* The originally sufficient 40-byte buffer becomes too small after the
 * allocation splits the arena into conventional and LoaderCode ranges. */
static void verify_map_buffer_growth(SkrEfiPages *pages) {
    const uint64_t sentinel=UINT64_C(0x5a5a5a5a5a5a5a5a);
    const uint64_t short_buffer=(UINT64_C(1)<<63)|5;
    put(OUTPUT,40);
    put(OUTPUT+8,sentinel);
    put(OUTPUT+16,sentinel);
    put(OUTPUT+24,sentinel);
    for (unsigned i=56;i<=144;i+=8) put(OUTPUT+i,sentinel);
    assert(skr_efi_get_memory_map(pages,OUTPUT,OUTPUT+64,OUTPUT+8,OUTPUT+16,OUTPUT+24)==short_buffer);
    assert(get(OUTPUT,8)==80);
    assert(get(OUTPUT+8,8)==sentinel && get(OUTPUT+16,8)==sentinel && get(OUTPUT+24,8)==sentinel);
    for (unsigned i=56;i<=144;i+=8) assert(get(OUTPUT+i,8)==sentinel);
    /* Inspect the retry output before any other call can overwrite it. */
    assert(!skr_efi_get_memory_map(pages,OUTPUT,OUTPUT+64,OUTPUT+8,OUTPUT+16,OUTPUT+24));
    assert_map(2,1);
    assert(get(OUTPUT+56,8)==sentinel && get(OUTPUT+144,8)==sentinel);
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
    put(OUTPUT,REQUEST_BASE);
    assert(!skr_efi_allocate_pages(&pages,2,1,REQUEST,OUTPUT) && get(OUTPUT,8)==REQUEST_BASE);
    verify_map_buffer_growth(&pages);
    for (size_t i=0;i<(size_t)REQUEST*P;++i) assert(arena[REQUEST_BASE-ARENA+i]==0);
    put(REQUEST_BASE,1); put(END-8,2);
    assert(get(REQUEST_BASE,8)==1 && get(END-8,8)==2);
    assert(!skr_efi_free_pages(&pages,REQUEST_BASE,REQUEST));
    verify_map(&pages,3,0);
    puts("8192 exact LoaderCode pages RW/NX, 16 spare, short-map retry and map keys 1/2/3: PASS");
}
