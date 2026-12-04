/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Direct-entry diagnostic for a trusted test kernel. This is not firmware,
 * a bootloader, or a host I/O bridge. The guest runs only in disposable RAM. */
#define _POSIX_C_SOURCE 200809L
#include "skrillex/linux_bzimage.h"
#include "skrillex/x64_run.h"

#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    RAM_BYTES=128*1024*1024, HUGE_PAGE=2*1024*1024, PAGE=4096,
    PARAMS=0x90000, PT=0x100000, GDT=PT+3*PAGE, STACK_TOP=0x200000,
    MAX_FILE=64*1024*1024, BUDGET=65536, MAX_SLICES=2304, DEEP_BUDGET=1000000, DEEP_SLICES=4096
};

static void put64(uint8_t *p, uint64_t v) {
    for (unsigned i=0;i<8;++i,v>>=8) p[i]=(uint8_t)v;
}

static uint64_t fold(const void *bytes,size_t n) {
    const uint8_t *p=bytes;
    uint64_t hash=UINT64_C(14695981039346656037);
    for (size_t i=0;i<n;++i) hash=(hash^p[i])*UINT64_C(1099511628211);
    return hash;
}

static uint8_t *stage(const char *path,SkrLinuxBzImage *image) {
    const int fd=open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);
    if (fd<0) return NULL;
    struct stat st;
    if (fstat(fd,&st)!=0 || !S_ISREG(st.st_mode) || st.st_size<=0 || st.st_size>MAX_FILE) {
        close(fd);
        return NULL;
    }
    FILE *file=fdopen(fd,"rb");
    if (!file) { close(fd); return NULL; }
    uint8_t header[SKR_LINUX_BZIMAGE_HEADER_BYTES];
    uint8_t *ram=NULL;
    const size_t n=fread(header,1,sizeof header,file), len=(size_t)st.st_size;
    if (ferror(file) || skr_linux_bzimage_inspect_header(header,n,len,image)!=SKR_LINUX_BZIMAGE_OK)
        goto done;

    /* Seed the linker's preferred 2 MiB-aligned base, never a physical
     * host address. Keep the maximum decompressor footprint inside RAM. */
    const uint64_t base=image->preferred_address;
    if (base<STACK_TOP || base>=RAM_BYTES || !image->kernel_alignment ||
        (image->kernel_alignment&(image->kernel_alignment-1u)) ||
        base%image->kernel_alignment || base%HUGE_PAGE ||
        image->init_size<image->protected_size || image->init_size>RAM_BYTES-base)
        goto done;

    ram=calloc(RAM_BYTES,1);
    if (!ram) goto done;
    static const SkrLinuxE820Entry e820[]={
        {0,0x80000,SKR_LINUX_E820_RAM},
        {0x80000,STACK_TOP-0x80000,SKR_LINUX_E820_RESERVED},
        {STACK_TOP,RAM_BYTES-STACK_TOP,SKR_LINUX_E820_RAM}
    };
    if (skr_linux_bzimage_build_zero_page(header,n,len,e820,3,0,ram+PARAMS)!=SKR_LINUX_BZIMAGE_OK ||
        fseek(file,(long)image->protected_offset,SEEK_SET)!=0 ||
        fread(ram+(size_t)base,1,image->protected_size,file)!=image->protected_size) {
        free(ram);
        ram=NULL;
    }
done:
    fclose(file);
    return ram;
}

static int usage(const char *exe) {
    fprintf(stderr,"usage: %s trusted-bzImage [native] [--deep]\n",exe);
    return 2;
}

static void stop_bytes(const SkrMachine *machine,const SkrX64MmuConfig *initial,
                       const SkrX64SystemState *state,const uint8_t *ram) {
    SkrX64MmuConfig active=*initial;
    if (state->cr3_loaded) active.cr3=state->cr3;
    if (state->cr4_loaded) active.cr4=state->cr4;
    if (state->mmu_controls_loaded) {
        active.nx_enabled=state->nx_enabled;
        active.write_protect=state->write_protect;
        active.cr0_extra_flags=state->cr0_extra_flags;
    }
    fputs("bytes=",stdout);
    size_t n=0;
    for (;n<15 && n<=UINT64_MAX-state->rip;++n) {
        SkrX64MmuResult walk;
        if (skr_x64_mmu_probe(machine,&active,state->rip+n,SKR_X64_MMU_EXECUTE,
                              state->cs&3u,&walk)!=SKR_X64_MMU_OK ||
            walk.physical_address>=RAM_BYTES) break;
        printf("%02x",(unsigned)ram[walk.physical_address]);
    }
    if (!n) fputs("unavailable",stdout);
    putchar('\n');
}

int main(int argc,char **argv) {
    if (argc<2) return usage(argv[0]);
    int native=0, deep=0;
    for (int arg=2;arg<argc;++arg) {
        if (!native && !strcmp(argv[arg],"native")) native=1;
        else if (!deep && !strcmp(argv[arg],"--deep")) deep=1;
        else return usage(argv[0]);
    }
    const size_t budget=deep?DEEP_BUDGET:BUDGET, max_slices=deep?DEEP_SLICES:MAX_SLICES;
    SkrLinuxBzImage image;
    uint8_t *ram=stage(argv[1],&image);
    if (!ram) { fputs("bzImage entry staging rejected\n",stderr); return 2; }

    put64(ram+PT,PT+PAGE+3);
    put64(ram+PT+PAGE,PT+2*PAGE+3);
    for (size_t i=0;i<RAM_BYTES/HUGE_PAGE;++i)
        put64(ram+PT+2*PAGE+i*8,(uint64_t)i*HUGE_PAGE+0x83);
    put64(ram+GDT+8,UINT64_C(0x00af9a000000ffff));
    put64(ram+GDT+16,UINT64_C(0x00cf92000000ffff));

    SkrMachine machine={0};
    SkrX64Lapic lapic={0};
    if (skr_machine_map_ram(&machine,0,ram,RAM_BYTES,
          SKR_MACHINE_READ|SKR_MACHINE_WRITE|SKR_MACHINE_EXECUTE)!=SKR_MACHINE_OK ||
        skr_x64_lapic_map(&lapic,&machine,SKR_X64_LAPIC_BASE)!=SKR_MACHINE_OK) {
        free(ram);
        return 2;
    }
    const SkrX64MmuConfig pg={.cr3=PT,.physical_address_bits=48,.write_protect=1,
                             .cr4=SKR_X64_CR4_PAE};
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    const uint64_t entry=image.preferred_address+image.entry_offset-image.protected_offset;
    SkrX64SystemState state={.rip=entry,.cs=8,.ss=16,.segments_loaded=1,.gdtr_base=GDT,
                             .gdtr_limit=23,.gdtr_loaded=1,
                             .rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
                             .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
    state.registers[4]=STACK_TOP;
    state.registers[6]=PARAMS;
    SkrX64RunResult result={0};
    const SkrX64RunMode mode=native ? SKR_X64_RUN_NATIVE : SKR_X64_RUN_REFERENCE;
    printf("probe=direct-entry-not-boot entry=0x%" PRIx64 " rsi=0x%x budget=%zu max-slices=%zu\n",entry,PARAMS,budget,max_slices);
    size_t instructions=0, blocks=0, slices=0;
    SkrX64RunStatus status;
    do {
        status=skr_x64_run_system(&machine,&pg,&config,0,RAM_BYTES,
                                  &state,budget-instructions,mode,&result);
        instructions+=result.instructions;
        blocks+=result.native_blocks;
        ++slices;
        /* REP iterations may use up a work slice without retiring an instruction. */
    } while (status==SKR_X64_RUN_BUDGET_EXHAUSTED &&
             instructions<budget && slices<max_slices);
    printf("stop=%s rip=0x%" PRIx64 " retired=%zu opcode=0x%x native-blocks=%zu slices=%zu\n",
           skr_x64_run_status_name(status),state.rip,instructions,
           (unsigned)result.stop_opcode,blocks,slices);
    printf("rflags=%016" PRIx64 " defined=%016" PRIx64 " ram-fnv1a=%016" PRIx64 " gprs=",
           state.rflags,state.defined_flags,fold(ram,RAM_BYTES));
    for (size_t i=0;i<16;++i) printf("%s%016" PRIx64,i?",":"",state.registers[i]);
    putchar('\n');
    printf("cr3=%" PRIx64 " cr4=%" PRIx64 " gdtr=%" PRIx64 ":%x idtr=%" PRIx64 ":%x\n",
           state.cr3_loaded?state.cr3:pg.cr3,state.cr4_loaded?state.cr4:pg.cr4,
           state.gdtr_base,(unsigned)state.gdtr_limit,state.idtr_base,(unsigned)state.idtr_limit);
    printf("lapic-fnv1a=%016" PRIx64 " pci=absent\n",fold(&lapic,sizeof lapic));
    if (status==SKR_X64_RUN_UNSUPPORTED_GUEST) stop_bytes(&machine,&pg,&state,ram);
    free(ram);
    if (status==SKR_X64_RUN_INVALID_ARGUMENT || status==SKR_X64_RUN_NATIVE_UNAVAILABLE ||
        status==SKR_X64_RUN_OUT_OF_MEMORY) return 2;
    /* A stopped kernel, even HLT or a reached budget, is not a boot. */
    return 10;
}
