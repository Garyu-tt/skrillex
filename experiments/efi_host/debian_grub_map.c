/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Internal consumer of the sealed fd from debian_grub_preflight.py. */
#define _GNU_SOURCE
#include "skrillex/x64_mmu.h"
#include "skrillex/pe64_image.h"
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>

enum { SNAPSHOT_SIZE = 0x28f5c0, IMAGE_BUDGET = 0x28f000 };

/* Dry-run layout uses the existing small arena. The extra leaf has physical
 * backing in the gap below ImageBase and no linear mapping of its own. */
static int inspect_paging(SkrMachine *map, const SkrPe64Image *image) {
    enum { PAGE = 4096, ROOT = 0x1000, LEAF0 = 0x4000, LEAF1 = 0x9000 };
    uint8_t services[4*PAGE] = {0}, low_tables[4*PAGE] = {0}, extra_table[PAGE] = {0};
    const unsigned permissions[] = {SKR_MACHINE_READ, SKR_MACHINE_READ|SKR_MACHINE_EXECUTE,
                                    SKR_MACHINE_READ|SKR_MACHINE_WRITE, SKR_MACHINE_READ|SKR_MACHINE_WRITE};
    for (unsigned i=0; i<4; ++i)
        if (skr_machine_map_ram(map,0x5000+i*PAGE,services+i*PAGE,PAGE,permissions[i])) return 1;
    size_t visible = map->region_count;
    if (skr_machine_map_ram(map,ROOT,low_tables,sizeof low_tables,3) ||
        skr_machine_map_ram(map,LEAF1,extra_table,PAGE,3)) return 1;
    for (unsigned i=0; i<3; ++i)
        if (skr_machine_write_le(map,ROOT+i*PAGE,8,(ROOT+(i+1)*PAGE)|7)) return 1;
    if (skr_machine_write_le(map,0x3008,8,LEAF1|7)) return 1;
    const SkrX64MmuConfig config = {.cr3=ROOT,.physical_address_bits=48,.write_protect=1,.nx_enabled=1};
    SkrX64MmuResult walk;
    size_t charged = sizeof low_tables + sizeof extra_table;
    for (size_t i=0; i<visible; ++i) {
        const SkrMachineRegion *region = &map->regions[i];
        if (region->base%PAGE || region->last%PAGE != PAGE-1 || region->last>=0x400000) return 1;
        charged += region->last-region->base+1;
        for (uint64_t addr=region->base; addr<=region->last; addr+=PAGE) {
            uint64_t table = addr < 0x200000 ? LEAF0 : LEAF1;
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
    const uint64_t absent[] = {0,ROOT,LEAF0,LEAF1,image->base+image->size};
    for (size_t i=0;i<sizeof absent/sizeof absent[0];++i)
        if (skr_x64_mmu_probe(map,&config,absent[i],SKR_X64_MMU_READ,3,&walk) != SKR_X64_MMU_PAGE_FAULT ||
            (walk.page_fault_error & SKR_X64_MMU_PF_PRESENT)) return 1;
    if (charged != IMAGE_BUDGET + 9*PAGE) return 1;
    printf("Guest backing %zu/2719744 bytes: image %u, service pages 12288, arena 4096, page tables 20480\n",
           charged, IMAGE_BUDGET);
    return 0;
}

static int inspect(const SkrPe64Image *image) {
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
    if (inspect_paging(&map,image)) return 1;
    printf("Physical image map: %zu regions, %zu/%u bytes, entry 0x%" PRIx64
           " RX, data NX, certificate outside map\n",image_regions,total,IMAGE_BUDGET,image->entry);
    return 0;
}

int main(int argc, char **argv) {
    if (argc != 2) return 2;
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
    SkrPe64Image image = {0};
    SkrPe64Status status = skr_pe64_load_efi_application(snapshot,SNAPSHOT_SIZE,&image);
    int rc = 1;
    if (status != SKR_PE64_OK)
        fprintf(stderr,"EFI image loader status %d: %s\n",(int)status,skr_pe64_status_name(status));
    else rc = inspect(&image);
    skr_pe64_free(&image);
    munmap((void *)snapshot,SNAPSHOT_SIZE);
    return rc;
}
