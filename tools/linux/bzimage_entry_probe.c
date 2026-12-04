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
    MAX_FILE=64*1024*1024, BUDGET=65536, MAX_SLICES=2304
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

int main(int argc,char **argv) {
    if (argc<2 || argc>3 || (argc==3 && strcmp(argv[2],"native"))) {
        fprintf(stderr,"usage: %s trusted-bzImage [native]\n",argv[0]);
        return 2;
    }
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
    const SkrX64RunMode mode=argc==3 ? SKR_X64_RUN_NATIVE : SKR_X64_RUN_REFERENCE;
    printf("probe=direct-entry-not-boot entry=0x%" PRIx64 " rsi=0x%x budget=%d max-slices=%d\n",entry,PARAMS,BUDGET,MAX_SLICES);
    size_t instructions=0, blocks=0, slices=0;
    SkrX64RunStatus status;
    do {
        status=skr_x64_run_system(&machine,&pg,&config,0,RAM_BYTES,
                                  &state,BUDGET-instructions,mode,&result);
        instructions+=result.instructions;
        blocks+=result.native_blocks;
        ++slices;
        /* REP iterations may use up a work slice without retiring an instruction. */
    } while (status==SKR_X64_RUN_BUDGET_EXHAUSTED &&
             instructions<BUDGET && slices<MAX_SLICES);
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
    free(ram);
    if (status==SKR_X64_RUN_INVALID_ARGUMENT || status==SKR_X64_RUN_NATIVE_UNAVAILABLE ||
        status==SKR_X64_RUN_OUT_OF_MEMORY) return 2;
    /* A stopped kernel, even HLT or a reached budget, is not a boot. */
    return 10;
}
