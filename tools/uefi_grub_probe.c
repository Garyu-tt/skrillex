/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded probe for a trusted, locally generated x86-64 GRUB EFI image.
 * No disk, network, console, firmware handles, or actual EFI environment.
 */
#include "skrillex/pe64_image.h"
#include "skrillex/uefi_x64_services.h"
#include "skrillex/x64_run.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE=4096, PT=0x100000, STACK=0x200000, STACK_SIZE=65536,
       IMAGE=0x400000, STUB=0x9000000, DATA=STUB+PAGE,
       RAM=DATA+PAGE, RETURN=STUB+0x800 };

static void put(uint8_t *p, uint64_t value) {
    for (unsigned i=0;i<8;++i,value>>=8) p[i]=(uint8_t)value;
}

static int map(SkrMachine *m,uint64_t address,uint8_t *bytes,size_t size,unsigned access) {
    return skr_machine_map_ram(m,address,bytes,size,access)==SKR_MACHINE_OK;
}

static SkrPe64Status load(const char *path,SkrPe64Image *image) {
    SkrPe64Status ret=SKR_PE64_INVALID_FORMAT;
    FILE *file=fopen(path,"rb");
    if (!file) return ret;
    if (fseek(file,0,SEEK_END)==0) {
        const long length=ftell(file);
        if (length>0 && length<=SKR_PE64_MAX_FILE_BYTES && fseek(file,0,SEEK_SET)==0) {
            uint8_t *bytes=malloc((size_t)length);
            if (!bytes) ret=SKR_PE64_NO_MEMORY;
            else if (fread(bytes,1,(size_t)length,file)==(size_t)length)
                ret=skr_pe64_load_efi_at(bytes,(size_t)length,IMAGE,image);
            free(bytes);
        }
    }
    fclose(file);
    return ret;
}

static int probe(const SkrPe64Image *image,SkrX64RunMode mode) {
    uint8_t tables[3*PAGE]={0}, code[PAGE]={0}, data[PAGE]={0};
    uint8_t stack[STACK_SIZE]={0}, free_page[PAGE]={0};
    SkrMachine machine={0}; SkrX64Lapic lapic={0};
    const unsigned r=SKR_MACHINE_READ,w=SKR_MACHINE_WRITE,x=SKR_MACHINE_EXECUTE;
    put(tables,PT+PAGE+3);
    put(tables+PAGE,PT+PAGE*2+3);
    for (unsigned i=0;i<=RAM/0x200000u;++i) put(tables+PAGE*2+i*8,i*UINT64_C(0x200000)+0x83);
    if (!map(&machine,PT,tables,sizeof tables,r|w) ||
        !map(&machine,STACK,stack,sizeof stack,r|w) ||
        !map(&machine,STUB,code,sizeof code,r|x) ||
        !map(&machine,DATA,data,sizeof data,r|w) ||
        !map(&machine,RAM,free_page,sizeof free_page,r|w) ||
        skr_x64_lapic_map(&lapic,&machine,SKR_X64_LAPIC_BASE)!=SKR_MACHINE_OK)
        return 2;

    for (size_t j=0;j<image->section_count;++j) {
        const SkrPe64Section *s=image->sections+j;
        unsigned access=0;
        if (s->permissions&SKR_PE64_SECTION_READ) access|=r;
        if (s->permissions&SKR_PE64_SECTION_WRITE) access|=w;
        if (s->permissions&SKR_PE64_SECTION_EXECUTE) access|=x;
        if (!map(&machine,s->base,s->bytes,s->size,access)) return 3;
    }
    uint64_t slots[SKR_UEFI_X64_BOOT_SLOT_COUNT];
    const SkrUefiX64SystemPointers pointers={
        .vendor=DATA+0x400,.runtime_services=DATA+0x500,.boot_services=DATA+0x200
    };
    SkrUefiX64Entry entry;
    if (!skr_uefi_x64_prepare_static_map_services(STUB,RAM,1,code,slots) ||
        !skr_uefi_x64_boot_table(slots,data+0x200) || !skr_uefi_x64_system_table(&pointers,data) ||
        !skr_uefi_x64_prepare_entry(DATA+0x700,DATA,STACK+STACK_SIZE,RETURN,&entry))
        return 4;
    code[RETURN-STUB]=0xf4;
    memcpy(stack+STACK_SIZE-sizeof entry.stack,entry.stack,sizeof entry.stack);
    const SkrX64MmuConfig pg={.cr3=PT,.physical_address_bits=48,.write_protect=1};
    const SkrX64SystemConfig config={.idt={.cs=8,.ss=16},.lapic=&lapic};
    /* Microsoft x64 function entry requires DF clear. Seed architectural
     * defined flags rather than treating a trusted EFI entry as unknown CPU state. */
    SkrX64SystemState state={.rip=image->entry,.rflags=SKR_X64_INTERRUPT_RFLAGS_FIXED,
                            .defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS};
    memcpy(state.registers,entry.registers,sizeof entry.registers);
    SkrX64RunResult result={0};
    const SkrX64RunStatus status=skr_x64_run_system(&machine,&pg,&config,IMAGE,
                                          STUB+PAGE-IMAGE,&state,100000,mode,&result);
    printf("guest-stop=%s rip=0x%" PRIx64 " opcode=0x%x rax=0x%" PRIx64
           " retired=%zu native-blocks=%" PRIu64 "\n",skr_x64_run_status_name(status),state.rip,
           result.stop_opcode,state.registers[0],result.instructions,(uint64_t)result.native_blocks);
    printf("rcx=0x%" PRIx64 " rdi=0x%" PRIx64 " cr2=0x%" PRIx64
           " memory=0x%" PRIx64 " width=%u mmu=%d machine=%d ir=%d\n",
           state.registers[1],state.registers[7],state.cr2,result.memory_address,
           (unsigned)result.memory_width,(int)result.mmu_status,(int)result.memory_status,
           (int)result.ir_status);
    if (state.rip>=IMAGE && state.rip-IMAGE<image->size) {
        const size_t offset=(size_t)(state.rip-IMAGE);
        printf("image-rva=0x%zx bytes=",offset);
        for (size_t j=offset;j<image->size && j-offset<12;++j) printf("%02x",image->bytes[j]);
        putchar('\n');
    }
    return status==SKR_X64_RUN_HALTED && state.rip==RETURN+1 ? 0 : 10;
}

int main(int argc,char **argv) {
    if (argc<2 || argc>3 || (argc==3 && strcmp(argv[2],"native"))) {
        fprintf(stderr,"usage: %s BOOTX64.EFI [native]\n",argv[0]);
        return 1;
    }
    if (argc==3 && skr_native_code_capability()==SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        fputs("native AArch64 unavailable on this host\n",stderr);
        return 2;
    }
    SkrPe64Image image={0};
    const SkrPe64Status status=load(argv[1],&image);
    printf("efi-load=%s base=0x%" PRIx64 " entry=0x%" PRIx64 " sections=%zu\n",
           skr_pe64_status_name(status),image.base,image.entry,image.section_count);
    const int ret=status==SKR_PE64_OK
        ? probe(&image,argc==3 ? SKR_X64_RUN_NATIVE : SKR_X64_RUN_REFERENCE) : 3;
    skr_pe64_free(&image);
    return ret;
}
