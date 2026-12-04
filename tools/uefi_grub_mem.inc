/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Probe-only dispatcher for trusted EFI. Addresses remain guest addresses.
 * Pending writes are restricted to ordinary identity-mapped stack/arena RAM;
 * no file, system, or network operations are exposed to the guest. */
enum { ALLOC_PAGES=2, FREE_PAGES=3, GET_MAP=4, ALLOC_POOL=5, FREE_POOL=6,
       MEM_TRAP=0x500, ARENA=0x9200000, ARENA_PAGES=12288, POOL_PAGES=256, POOL_BASE=ARENA+ARENA_PAGES*PAGE,
       ARENA_BYTES=(ARENA_PAGES+POOL_PAGES)*PAGE };
static uint64_t get64(const uint8_t *p) {
    uint64_t v=0;
    for (unsigned i=0;i<8;++i) v|=(uint64_t)p[i]<<(8*i);
    return v;
}
static int inside(uint64_t a,size_t n,uint64_t l,size_t len) {
    return n && n<=len && a>=l && a-l<=len-n;
}
static int span(const SkrMachine *m,const SkrX64MmuConfig *pg,uint64_t at,size_t n,unsigned wr) {
    if (!inside(at,n,STACK,STACK_SIZE) && !inside(at,n,ARENA,ARENA_BYTES)) return 0;
    const uint64_t last=at+n-1;
    for (uint64_t j=at;;j=(j|UINT64_C(4095))+1) {
        SkrX64MmuResult walk={0};
        const SkrX64MmuAccess a=wr ? SKR_X64_MMU_WRITE : SKR_X64_MMU_READ;
        if (skr_x64_mmu_probe(m,pg,j,a,0,&walk)!=SKR_X64_MMU_OK ||
            walk.physical_address!=j) return 0;
        if ((j|UINT64_C(4095))>=last) break;
    }
    const uint8_t *read=NULL;
    return skr_machine_ram_span(m,at,n,wr ? SKR_MACHINE_WRITE : SKR_MACHINE_READ,&read)==SKR_MACHINE_OK;
}
static int touch(const SkrMachine *m,const SkrX64MmuConfig *pg,uint64_t at,size_t n,unsigned wr) {
    const uint64_t last=at+n-1;
    for (uint64_t j=at;;j=(j|UINT64_C(4095))+1) {
        SkrX64MmuResult walk={0};
        const SkrX64MmuAccess a=wr ? SKR_X64_MMU_WRITE : SKR_X64_MMU_READ;
        if (skr_x64_mmu_touch(m,pg,j,a,0,&walk)!=SKR_X64_MMU_OK ||
            walk.physical_address!=j) return 0;
        if ((j|UINT64_C(4095))>=last) break;
    }
    return 1;
}
static int load64(const SkrMachine *m,const SkrX64MmuConfig *pg,uint64_t a,uint64_t *v) {
    uint8_t b[8];
    if (!span(m,pg,a,8,0) || !touch(m,pg,a,8,0) ||
        skr_machine_read(m,a,b,8)!=SKR_MACHINE_OK) return 0;
    *v=get64(b);
    return 1;
}
static int commit(const SkrMachine *m,const SkrX64MmuConfig *pg,uint64_t a,const uint8_t *p,size_t n) {
    return touch(m,pg,a,n,1) && skr_machine_write(m,a,p,n)==SKR_MACHINE_OK;
}
static int store(const SkrMachine *m,const SkrX64MmuConfig *pg,uint64_t a,uint64_t v,size_t n) {
    uint8_t b[8];
    put(b,v);
    return commit(m,pg,a,b,n);
}
static int overlap(uint64_t a,size_t n,uint64_t b,size_t z) {
    return a<=b ? b-a<n : a-b<z;
}
static uint64_t memory_call(const SkrMachine *m,const SkrX64MmuConfig *pg,
                            SkrEfiArena *arena,SkrEfiArena *pool,unsigned slot,const uint64_t *v) {
    const uint64_t c=v[1],d=v[2],r8=v[8],r9=v[9];
    uint64_t value=0,rc;
    switch(slot) {
    case ALLOC_PAGES:
        if (!span(m,pg,r9,8,1) ||
            !touch(m,pg,r9,8,1) ||
            ((uint32_t)c!=SKR_EFI_ANY && !load64(m,pg,r9,&value))) return SKR_EFI_INVALID;
        rc=skr_efi_allocate_pages(arena,(uint32_t)c,(uint32_t)d,r8,&value);
        return rc ? rc : (store(m,pg,r9,value,8) ? 0 : SKR_EFI_INVALID);
    case FREE_PAGES:
        return skr_efi_free_pages(arena,c,d);
    case ALLOC_POOL:
        if (!span(m,pg,r8,8,1) || !touch(m,pg,r8,8,1)) return SKR_EFI_INVALID;
        rc=skr_efi_allocate_pool(pool,(uint32_t)c,d,&value);
        return rc ? rc : (store(m,pg,r8,value,8) ? 0 : SKR_EFI_INVALID);
    case FREE_POOL:
        return skr_efi_free_pool(pool,c);
    case GET_MAP: {
        uint8_t bytes[(ARENA_PAGES+1)*SKR_EFI_DESCRIPTOR_BYTES];
        uint64_t ver=0,key=0;
        size_t used=sizeof bytes;
        if (!load64(m,pg,c,&value) || !span(m,pg,c,8,1)) return SKR_EFI_INVALID;
        rc=skr_efi_arena_map(arena,bytes,&used,&key);
        if (rc) return rc;
        /* Firmware backing pool is pre-reserved BootServicesData, not EFI
         * conventional memory available for fixed-address heap allocation. */
        put(bytes+used,4); put(bytes+used+8,POOL_BASE); put(bytes+used+16,0);
        put(bytes+used+24,POOL_PAGES); put(bytes+used+32,8);
        used+=SKR_EFI_DESCRIPTOR_BYTES;
        key+=pool->key-1;
        if (value<used)
            return store(m,pg,c,used,8) ? SKR_EFI_SMALL : SKR_EFI_INVALID;
        if (v[4]>UINT64_MAX-40 || !load64(m,pg,v[4]+40,&ver) ||
            !span(m,pg,d,used,1) || !span(m,pg,r8,8,1) || !span(m,pg,r9,8,1) || !span(m,pg,ver,4,1))
            return SKR_EFI_INVALID;
        const uint64_t addr[]={c,d,r8,r9,ver};
        const size_t widths[]={8,used,8,8,4};
        for (size_t j=0;j<5;++j) for (size_t k=j+1;k<5;++k)
            if (overlap(addr[j],widths[j],addr[k],widths[k])) return SKR_EFI_INVALID;
        for (size_t j=0;j<5;++j) if (!touch(m,pg,addr[j],widths[j],1)) return SKR_EFI_INVALID;
        if (!commit(m,pg,d,bytes,used) || !store(m,pg,c,used,8) || !store(m,pg,r8,key,8) ||
            !store(m,pg,r9,SKR_EFI_DESCRIPTOR_BYTES,8) || !store(m,pg,ver,1,4)) return SKR_EFI_INVALID;
        return 0;
    }
    default:
        return SKR_EFI_INVALID;
    }
}
