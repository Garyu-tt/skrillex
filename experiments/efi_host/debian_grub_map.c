/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Internal consumer of the sealed fd from debian_grub_preflight.py. */
#define _GNU_SOURCE
#include "skrillex/x64_mmu.h"
#include "skrillex/pe64_image.h"
#include "skrillex/efi_pages.h"
#include <string.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>

enum { SNAPSHOT_SIZE = 0x28f5c0, IMAGE_BUDGET = 0x28f000 };

enum { PAGE = 4096, ROOT = 0x1000, LEAF0 = 0x4000, LEAF1 = 0x9000,
       EXTRA_TABLES = 0x300000, ARENA = 0x400000, LARGE_END = ARENA + PAGE * SKR_EFI_MAX_PAGES,
       LEAF_BYTES = PAGE * 512, EXTRA_COUNT = (LARGE_END - ARENA + LEAF_BYTES - 1) / LEAF_BYTES };

#ifdef SKR_DEBIAN_ENTRY
#include "debian_entry.inc"
#include <openssl/sha.h>
#endif

static uint64_t leaf(unsigned index) {
    if (index == 0) return LEAF0;
    if (index == 1) return LEAF1;
    return EXTRA_TABLES + (index - 2) * PAGE;
}

/* All backing remains live until inspection finishes. No guest CPU is linked. */
static int inspect_paging(SkrMachine *map, const SkrPe64Image *image, uint8_t *arena, int extended) {
#ifndef SKR_DEBIAN_ENTRY
    (void)extended;
#endif
    uint8_t services[4*PAGE] = {0}, low_tables[4*PAGE] = {0}, extra_table[PAGE] = {0};
    uint8_t arena_tables[EXTRA_COUNT * PAGE] = {0};
    SkrEfiPages registry = {0};
    const unsigned permissions[] = {SKR_MACHINE_READ, SKR_MACHINE_READ|SKR_MACHINE_EXECUTE,
                                    SKR_MACHINE_READ|SKR_MACHINE_WRITE, SKR_MACHINE_READ|SKR_MACHINE_WRITE};
    for (unsigned i=0; i<(arena ? 3u : 4u); ++i)
        if (skr_machine_map_ram(map,0x5000+i*PAGE,services+i*PAGE,PAGE,permissions[i])) return 1;
    if (arena && skr_efi_pages_map(&registry,map,ARENA,arena,SKR_EFI_MAX_PAGES)) return 1;
    size_t visible = map->region_count;
    if (skr_machine_map_ram(map,ROOT,low_tables,sizeof low_tables,3) ||
        skr_machine_map_ram(map,LEAF1,extra_table,PAGE,3)) return 1;
    for (unsigned i=0; i<3; ++i)
        if (skr_machine_write_le(map,ROOT+i*PAGE,8,(ROOT+(i+1)*PAGE)|7)) return 1;
    if (skr_machine_write_le(map,0x3008,8,LEAF1|7)) return 1;
    if (arena) {
        if (skr_machine_map_ram(map,EXTRA_TABLES,arena_tables,sizeof arena_tables,3)) return 1;
        for (unsigned i=0; i<EXTRA_COUNT; ++i)
            if (skr_machine_write_le(map,0x3000+8*(2+i),8,leaf(2+i)|7)) return 1;
    }
    const SkrX64MmuConfig config = {.cr3=ROOT,.physical_address_bits=48,.write_protect=1,.nx_enabled=1};
    SkrX64MmuResult walk;
    size_t charged = sizeof low_tables + sizeof extra_table + (arena ? sizeof arena_tables : 0);
    for (size_t i=0; i<visible; ++i) {
        const SkrMachineRegion *region = &map->regions[i];
        if (region->base%PAGE || region->last%PAGE != PAGE-1 || region->last>=(arena ? LARGE_END : ARENA)) return 1;
        charged += region->last-region->base+1;
        for (uint64_t addr=region->base; addr<=region->last; addr+=PAGE) {
            uint64_t table = leaf((unsigned)(addr/LEAF_BYTES));
            uint64_t flags = (region->permissions & SKR_MACHINE_WRITE) ? 7 : 5;
            if (!(region->permissions & SKR_MACHINE_EXECUTE)) flags |= UINT64_C(1)<<63;
            if (skr_machine_write_le(map,table+8*((addr/PAGE)%512),8,addr|flags)) return 1;
            for (unsigned access=0; access<3; ++access) {
                int allowed = (region->permissions & (1u<<access)) != 0;
                SkrX64MmuStatus status = skr_x64_mmu_probe(map,&config,addr,access,3,&walk);
                if (allowed ? (status != SKR_X64_MMU_OK || walk.physical_address != addr)
                            : status != SKR_X64_MMU_PAGE_FAULT) return 1;
            }
        }
    }
    const uint64_t absent[] = {0,ROOT,LEAF0,LEAF1,image->base+image->size,EXTRA_TABLES,ARENA-1,LARGE_END};
    for (size_t i=0;i<sizeof absent/sizeof absent[0];++i)
        if (skr_x64_mmu_probe(map,&config,absent[i],SKR_X64_MMU_READ,3,&walk) != SKR_X64_MMU_PAGE_FAULT ||
            (walk.page_fault_error & SKR_X64_MMU_PF_PRESENT)) return 1;
#ifdef SKR_DEBIAN_ENTRY
    if (!arena || charged != IMAGE_BUDGET + (3+5+EXTRA_COUNT+SKR_EFI_MAX_PAGES)*PAGE) return 1;
    return first_entry(map,image,&config,services,extended,&registry);
#endif
    if (arena) {
        uint64_t first, tail;
        const uint64_t slot = 0x7000;
        const unsigned request = 8192, remaining = SKR_EFI_MAX_PAGES - request;
        if (charged != IMAGE_BUDGET + (3+5+EXTRA_COUNT+SKR_EFI_MAX_PAGES)*PAGE ||
            skr_efi_allocate_pages(&registry,0,2,request,slot) ||
            skr_machine_read_le(map,slot,8,&first) || first != ARENA ||
            skr_efi_allocate_pages(&registry,0,2,remaining,slot) ||
            skr_machine_read_le(map,slot,8,&tail) || tail != first+request*PAGE ||
            skr_machine_write_le(map,first,1,0x51) ||
            skr_machine_write_le(map,LARGE_END-1,1,0xa2) ||
            arena[0]!=0x51 || arena[SKR_EFI_MAX_PAGES*PAGE-1]!=0xa2) return 1;
        printf("Arena: %u pages allocated, %u more allocated; backing %zu bytes, tables %zu bytes\n",
               request,remaining,charged,(5+EXTRA_COUNT)*(size_t)PAGE);
        return 0;
    }
    if (charged != IMAGE_BUDGET + 9*PAGE) return 1;
    printf("Guest backing %zu/2719744 bytes: image %u, service pages 12288, arena 4096, page tables 20480\n",
           charged, IMAGE_BUDGET);
    return 0;
}

static int inspect(const SkrPe64Image *image, int large, int extended) {
    SkrMachine map = {0};
    if (image->section_count != 5 || image->size != IMAGE_BUDGET ||
        image->header_size > IMAGE_BUDGET ||
        skr_machine_map_ram(&map,image->base,image->bytes,image->header_size,SKR_MACHINE_READ))
        return 1;
    const unsigned r = SKR_MACHINE_READ, w = SKR_MACHINE_WRITE, x = SKR_MACHINE_EXECUTE;
    const unsigned expected[] = {r|x,r|w,r|w,r,r};
    size_t total = image->header_size;
    for (size_t i=0; i<image->section_count; ++i) {
        const SkrPe64Section *s = &image->sections[i];
        if (s->permissions != expected[i] || s->size > IMAGE_BUDGET-total ||
            skr_machine_map_ram(&map,s->base,s->bytes,s->size,s->permissions)) return 1;
        total += s->size;
    }
    const uint8_t *span;
    const SkrPe64Section *code = &image->sections[0];
    if (total != IMAGE_BUDGET || image->entry < code->base ||
        image->entry-code->base >= code->file_size ||
        skr_machine_ram_span(&map,image->entry,1,x,&span) != SKR_MACHINE_OK ||
        skr_machine_ram_span(&map,image->sections[1].base,1,x,&span) != SKR_MACHINE_PERMISSION ||
        skr_machine_ram_span(&map,image->base+IMAGE_BUDGET,1,r,&span) != SKR_MACHINE_UNMAPPED)
        return 1;
    size_t image_regions = map.region_count;
    uint8_t *arena = large ? calloc(SKR_EFI_MAX_PAGES,PAGE) : NULL;
    if (large && !arena) return 1;
    int result = inspect_paging(&map,image,arena,extended);
    free(arena);
    if (result) return 1;
    printf("Physical image map: %zu regions, %zu/%u bytes, entry 0x%" PRIx64
           " RX, data NX, certificate outside map\n",image_regions,total,IMAGE_BUDGET,image->entry);
    return 0;
}

int main(int argc, char **argv) {
    int extended=0;
#ifdef SKR_DEBIAN_ENTRY
    if (argc==3 && strcmp(argv[2],"--extended-entry")==0) extended=1;
    if (argc==3 && strcmp(argv[2],"--next-service")==0) extended=2;
#endif
    if (argc != 2 && !(argc == 3 && (extended || strcmp(argv[2],"--large-arena")==0))) return 2;
    char *end;
    long fd = strtol(argv[1],&end,10);
    if (!*argv[1] || *end || fd < 0 || fd > INT_MAX) return 2;
    struct stat info;
    const int required = F_SEAL_WRITE|F_SEAL_GROW|F_SEAL_SHRINK|F_SEAL_SEAL;
    int seals = fcntl((int)fd,F_GET_SEALS);
    if (seals < 0 || (seals & required) != required || fstat((int)fd,&info) ||
        info.st_size != SNAPSHOT_SIZE) return 2;
    const uint8_t *snapshot = mmap(NULL,SNAPSHOT_SIZE,PROT_READ,MAP_PRIVATE,(int)fd,0);
    if (snapshot == MAP_FAILED) return 2;
#ifdef SKR_DEBIAN_ENTRY
    /* Restrict the internal executable even if invoked outside the verifier. */
    static const unsigned char expected[SHA256_DIGEST_LENGTH] = {
        0x97,0x0b,0xcc,0xf3,0x0d,0x50,0xa1,0x0b,0x6f,0x85,0x59,0x47,0x4a,0x8d,0xe0,0xf6,
        0x12,0x18,0x43,0x1c,0x0f,0x96,0x9a,0x22,0x23,0x1f,0x8c,0x85,0x42,0x57,0x35,0x65
    };
    unsigned char digest[SHA256_DIGEST_LENGTH];
    if (!SHA256(snapshot,SNAPSHOT_SIZE,digest) || memcmp(digest,expected,sizeof digest)) {
        munmap((void *)snapshot,SNAPSHOT_SIZE);
        return 2;
    }
#endif
    SkrPe64Image image = {0};
    SkrPe64Status status = skr_pe64_load_efi_application(snapshot,SNAPSHOT_SIZE,&image);
    int rc = 1;
    if (status != SKR_PE64_OK)
        fprintf(stderr,"EFI image loader status %d: %s\n",(int)status,skr_pe64_status_name(status));
    else rc = inspect(&image,argc==3,extended);
    skr_pe64_free(&image);
    munmap((void *)snapshot,SNAPSHOT_SIZE);
    return rc;
}
