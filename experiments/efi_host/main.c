/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/efi_pages.h"
#include "skrillex/pe64_image.h"
#include "skrillex/x64_run.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Fixed, opt-in single-RX-section profile. Guest addresses are identity mapped.
 * Eight pages outside the PE image: four paging, tables, thunks, stack, arena. */
enum { PAGE = 4096, PT = 0x1000, TABLE = 0x5000, THUNK = 0x6000,
       STACK = 0x7000, ARENA = 0x8000, TEXT = 0x11000, END = THUNK + 8 };

static void put(uint8_t *p, unsigned n, uint64_t v) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8*i));
}

static void header(uint8_t *p, uint64_t signature, unsigned size) {
    put(p,8,signature);
    put(p+8,4,0x20064);
    put(p+12,4,size);
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < size; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    put(p+16,4,~crc);
}

static int launch(SkrPe64Image *image) {
    uint8_t pt[4*PAGE] = {0}, tables[PAGE] = {0}, thunks[PAGE] = {0};
    uint8_t stack[PAGE] = {0}, arena[PAGE] = {0};
    SkrMachine cpu = {0}, service_ram = {0};
    SkrEfiPages pages = {0};
    SkrX64Lapic lapic = {0};
    enum { R = SKR_MACHINE_READ, W = SKR_MACHINE_WRITE, X = SKR_MACHINE_EXECUTE };
    if (image->code_start != TEXT || image->section_count != 1 || image->sections[0].size > PAGE)
        return 2;
    if (skr_machine_map_ram(&cpu,PT,pt,sizeof pt,R|W) ||
        skr_machine_map_ram(&cpu,TABLE,tables,sizeof tables,R) ||
        skr_machine_map_ram(&cpu,THUNK,thunks,sizeof thunks,R|X) ||
        skr_machine_map_ram(&cpu,TEXT,image->sections[0].bytes,image->code_size,R|X) ||
        skr_machine_map_ram(&cpu,STACK,stack,sizeof stack,R|W) ||
        skr_machine_map_ram(&cpu,ARENA,arena,sizeof arena,R|W) ||
        skr_machine_map_ram(&service_ram,STACK,stack,sizeof stack,R|W) ||
        skr_efi_pages_map(&pages,&service_ram,ARENA,arena,1) ||
        skr_x64_lapic_map(&lapic,&cpu,SKR_X64_LAPIC_BASE)) return 2;

    for (unsigned i = 0; i < 3; ++i) put(pt+i*PAGE,8,(PT+(i+1)*PAGE)|7);
    const unsigned mapped[] = { TABLE, THUNK, STACK, ARENA, TEXT };
    for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i) {
        unsigned addr = mapped[i];
        uint64_t flags = addr == STACK || addr == ARENA ? 7 : 5;
        if (addr != THUNK && addr != TEXT) flags |= UINT64_C(1)<<63;
        put(pt+3*PAGE+8*(addr/PAGE),8,addr|flags);
    }
    const unsigned bs = 128;
    put(tables+96,8,TABLE+bs);
    for (unsigned i = 0; i < 3; ++i) {
        put(tables+bs+40+8*i,8,THUNK+i);
        thunks[i] = 0xc3;
    }
    header(tables,UINT64_C(0x5453595320494249),120);
    header(tables+bs,UINT64_C(0x56524553544f4f42),376);
    /* User code/data descriptors for the System runner's CPL3 profile. */
    put(tables+1024+8,8,UINT64_C(0x00affa000000ffff) | (UINT64_C(1)<<40));
    put(tables+1024+16,8,UINT64_C(0x00cff2000000ffff) | (UINT64_C(1)<<40));
    put(stack+PAGE-40,8,END);
    SkrX64MmuConfig paging = {.cr3=PT,.physical_address_bits=48,.write_protect=1,.nx_enabled=1};
    SkrX64SystemConfig sys = {.lapic=&lapic,.idt={.gdtr_loaded=1,.gdtr_base=TABLE+1024,.gdtr_limit=23}};
    SkrX64SystemState state = {.rip=image->entry,.rflags=2,.cs=11,.ss=19,.segments_loaded=1,
        .registers={[1]=0x10000,[2]=TABLE,[4]=STACK+PAGE-40}};
    unsigned calls[3] = {0};
    for (unsigned step = 0; step < 4096; ++step) {
        if (state.rip == END) {
            printf("EFI return 0x%" PRIx64 ", AllocatePages=%u FreePages=%u GetMemoryMap=%u key=%" PRIu64 "\n",
                   state.registers[0],calls[0],calls[1],calls[2],pages.key);
            return state.registers[0] || state.registers[4] != STACK+PAGE-32;
        }
        if (state.rip >= THUNK && state.rip < THUNK+3) {
            unsigned i = (unsigned)(state.rip-THUNK);
            ++calls[i];
            state.registers[0] = skr_efi_call_page_service(&pages,40+8*i,state.registers);
        } else if (state.rip < TEXT || state.rip-TEXT >= image->code_size) return 2;
        SkrX64RunResult result;
        SkrX64RunStatus status = skr_x64_run_system(&cpu,&paging,&sys,THUNK,
            TEXT+image->code_size-THUNK,&state,1,SKR_X64_RUN_REFERENCE,&result);
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED) {
            fprintf(stderr,"EFI stopped at 0x%" PRIx64 ": %s\n",state.rip,skr_x64_run_status_name(status));
            return 2;
        }
    }
    fprintf(stderr,"EFI instruction budget exhausted\n");
    return 2;
}

int main(int argc, char **argv) {
    if (argc != 3) { fprintf(stderr,"usage: %s RAM-limit-KiB fixture.efi\n",argv[0]); return 2; }
    char *end;
    unsigned long limit = strtoul(argv[1],&end,10);
    if (!*argv[1] || *end || limit < 40 || limit > 256) {
        fprintf(stderr,"fixed profile requires a RAM limit of 40..256 KiB\n"); return 2;
    }
    uint8_t file[1024];
    FILE *f = fopen(argv[2],"rb");
    if (!f) return 2;
    int ok = fread(file,1,sizeof file,f)==sizeof file && fgetc(f)==EOF && !ferror(f);
    fclose(f);
    /* Bound SizeOfImage before the PE loader allocates its private buffer. */
    const uint8_t offset[] = {0x80,0,0,0}, size[] = {0,0x20,0,0};
    if (!ok || memcmp(file+60,offset,4) || memcmp(file+0x98+56,size,4)) return 2;
    SkrPe64Image image = {0};
    if (skr_pe64_load_efi_application(file,sizeof file,&image) != SKR_PE64_OK) return 2;
    int result = launch(&image);
    skr_pe64_free(&image);
    return result;
}
