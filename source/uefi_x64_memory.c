/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_x64_memory.h"
#include <string.h>

enum { TYPE_MASK=15, POOL_BODY=16, POOL_HEAD=32 };
static int valid(const SkrEfiArena *a) { return a && a->pages && a->pages<=SKR_EFI_ARENA_MAX_PAGES; }
static int allowed(uint32_t type) { return type>=1 && type<=4; }
static void advance(SkrEfiArena *a) { if (!++a->key) ++a->key; }

int skr_efi_arena_init(SkrEfiArena *a,uint64_t base,size_t pages) {
    if (!a || !pages || pages>SKR_EFI_ARENA_MAX_PAGES || !base ||
        base%SKR_EFI_PAGE_BYTES || base>(UINT64_C(1)<<47)-pages*UINT64_C(4096))
        return 0;
    memset(a,0,sizeof *a);
    a->base=base; a->pages=pages; a->key=1;
    return 1;
}

static int free_run(const SkrEfiArena *a,size_t start,size_t n) {
    for (size_t j=0;j<n;++j) if (a->owner[start+j]) return 0;
    return 1;
}

static uint64_t allocate(SkrEfiArena *a,uint32_t mode,uint32_t type,uint64_t n,
                         uint64_t *address,unsigned pool) {
    if (!valid(a) || !address || !n || !allowed(type) || mode>SKR_EFI_ADDRESS)
        return SKR_EFI_INVALID;
    if (n>a->pages) return mode==SKR_EFI_ADDRESS ? SKR_EFI_NOT_FOUND : SKR_EFI_NO_MEMORY;
    const size_t count=(size_t)n;
    size_t start=0, choices=a->pages-count;
    if (mode==SKR_EFI_ADDRESS) {
        if (*address< a->base || (*address-a->base)%SKR_EFI_PAGE_BYTES) return SKR_EFI_NOT_FOUND;
        const uint64_t index=(*address-a->base)/SKR_EFI_PAGE_BYTES;
        if (index>choices || !free_run(a,(size_t)index,count)) return SKR_EFI_NOT_FOUND;
        start=(size_t)index;
    } else if (mode==SKR_EFI_MAX_ADDRESS) {
        if (*address<a->base) return SKR_EFI_NO_MEMORY;
        const uint64_t bytes=*address-a->base;
        /* Inclusive bound, without overflowing at UINT64_MAX. */
        const uint64_t limit=bytes/SKR_EFI_PAGE_BYTES+(bytes%SKR_EFI_PAGE_BYTES==SKR_EFI_PAGE_BYTES-1);
        if (limit<n) return SKR_EFI_NO_MEMORY;
        if (limit-n<choices) choices=(size_t)(limit-n);
        start=choices;
        for (;;) {
            if (free_run(a,start,count)) break;
            if (!start) return SKR_EFI_NO_MEMORY;
            --start;
        }
    } else {
        for (;start<=choices;++start) if (free_run(a,start,count)) break;
        if (start>choices) return SKR_EFI_NO_MEMORY;
    }
    memset(a->owner+start,(int)(type|(pool ? POOL_BODY : 0)),count);
    if (pool) a->owner[start]=(uint8_t)(type|POOL_HEAD);
    *address=a->base+start*UINT64_C(4096);
    advance(a);
    return 0;
}
uint64_t skr_efi_allocate_pages(SkrEfiArena *a,uint32_t mode,uint32_t type,uint64_t n,uint64_t *address) {
    return allocate(a,mode,type,n,address,0);
}
uint64_t skr_efi_allocate_pool(SkrEfiArena *a,uint32_t type,uint64_t bytes,uint64_t *address) {
    if (!bytes) return SKR_EFI_INVALID;
    return allocate(a,SKR_EFI_ANY,type,1+(bytes-1)/SKR_EFI_PAGE_BYTES,address,1);
}
static uint64_t page_index(const SkrEfiArena *a,uint64_t addr) {
    return addr>=a->base && (addr-a->base)%SKR_EFI_PAGE_BYTES==0
        ? (addr-a->base)/SKR_EFI_PAGE_BYTES : UINT64_MAX;
}
uint64_t skr_efi_free_pages(SkrEfiArena *a,uint64_t addr,uint64_t n) {
    if (!valid(a) || !n || addr%SKR_EFI_PAGE_BYTES) return SKR_EFI_INVALID;
    const uint64_t start=page_index(a,addr);
    if (start>=a->pages || n>a->pages-start) return SKR_EFI_NOT_FOUND;
    for (size_t j=0;j<n;++j) if (!allowed(a->owner[start+j])) return SKR_EFI_NOT_FOUND;
    memset(a->owner+start,0,(size_t)n);
    advance(a);
    return 0;
}
uint64_t skr_efi_free_pool(SkrEfiArena *a,uint64_t addr) {
    if (!valid(a)) return SKR_EFI_INVALID;
    const uint64_t start=page_index(a,addr);
    if (start>=a->pages || !(a->owner[start]&POOL_HEAD)) return SKR_EFI_INVALID;
    size_t end=(size_t)start+1;
    while (end<a->pages && (a->owner[end]&POOL_BODY)) ++end;
    memset(a->owner+start,0,end-(size_t)start);
    advance(a);
    return 0;
}
static void put(uint8_t *p,uint64_t v) {
    for (unsigned j=0;j<8;++j,v>>=8) p[j]=(uint8_t)v;
}
uint64_t skr_efi_arena_map(const SkrEfiArena *a,uint8_t *map,size_t *length,uint64_t *key) {
    if (!valid(a) || !length || !key) return SKR_EFI_INVALID;
    size_t ranges=1;
    for (size_t j=1;j<a->pages;++j)
        if ((a->owner[j]&TYPE_MASK)!=(a->owner[j-1]&TYPE_MASK)) ++ranges;
    const size_t needed=ranges*SKR_EFI_DESCRIPTOR_BYTES;
    if (*length<needed) { *length=needed; return SKR_EFI_SMALL; }
    if (!map) return SKR_EFI_INVALID;
    size_t offset=0;
    for (size_t start=0,end;start<a->pages;start=end) {
        const unsigned type=a->owner[start]&TYPE_MASK;
        for (end=start+1;end<a->pages && (a->owner[end]&TYPE_MASK)==type;++end) {}
        put(map+offset,type ? type : SKR_EFI_CONVENTIONAL);
        put(map+offset+8,a->base+start*UINT64_C(4096));
        put(map+offset+16,0);
        put(map+offset+24,end-start);
        put(map+offset+32,8); /* EFI_MEMORY_WB */
        offset+=SKR_EFI_DESCRIPTOR_BYTES;
    }
    *length=needed; *key=a->key;
    return 0;
}
