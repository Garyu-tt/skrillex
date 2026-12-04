/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded probe for a trusted, locally generated x86-64 GRUB EFI image.
 * Diagnostic text, bounded memory, runtime tracing and opt-in immutable
 * media fixture; no guest host-file or platform firmware access.
 */
#define _POSIX_C_SOURCE 200809L
#include "skrillex/pe64_image.h"
#include "skrillex/uefi_gpt_path.h"
#include "skrillex/uefi_x64_services.h"
#include "skrillex/uefi_x64_memory.h"
#include "skrillex/x64_run.h"

#include <fcntl.h>
#include <inttypes.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PAGE=4096, PT=0x100000, STACK=0x200000, STACK_SIZE=65536,
       IMAGE=0x400000, STUB=0x9000000, DATA=STUB+PAGE,
       RETURN=STUB+0x800, IMG_INTERFACE=STUB+2*PAGE, IMG_HANDLE=DATA+0x700, HANDLE_TRAP=0x560 };

enum { TEXT=0x900, TEXT_MODE=0x980, CAPTURE=0xa00, CAPACITY=512, TEXT_CODE=0x200 };
_Static_assert(DATA+CAPTURE==0x9001a00 && CAPACITY==512, "console thunks require fixed scratch address");
_Static_assert((unsigned)SKR_UEFI_X64_SERVICE_CODE_BYTES<=TEXT_CODE, "UEFI console overlaps boot services");

/* Microsoft x64 OutputString: RDX is a guest UTF-16 string. Append bounded
 * ASCII diagnostics (non-ASCII becomes '?') to a guest RAM scratch buffer.
 * Guest memory uses normal x86 checks; no host API, callbacks or I/O. */
static const uint8_t output_string[]={
    0x48, 0x85, 0xd2, 0x74, 0x37, 0x41, 0xb8, 0x00, 0x1a, 0x00,
    0x09, 0x4d, 0x8b, 0x08, 0x49, 0x81, 0xf9, 0x00, 0x02, 0x00,
    0x00, 0x73, 0x1f, 0x0f, 0xb7, 0x02, 0x85, 0xc0, 0x74, 0x18,
    0x83, 0xf8, 0x7f, 0x76, 0x05, 0xb8, 0x3f, 0x00, 0x00, 0x00,
    0x43, 0x88, 0x44, 0x08, 0x08, 0x49, 0xff, 0xc1, 0x48, 0x83,
    0xc2, 0x02, 0xeb, 0xd8, 0x4d, 0x89, 0x08, 0x31, 0xc0, 0xc3,
    0x48, 0xb8, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0xc3,
};
_Static_assert(STUB+TEXT_CODE+sizeof output_string<=RETURN, "console thunk exceeds RX scratch");

static void put(uint8_t *p, uint64_t value) {
    for (unsigned i=0;i<8;++i,value>>=8) p[i]=(uint8_t)value;
}

#include "uefi_grub_mem.inc"
#include "uefi_grub_rt.inc"
#include "uefi_grub_volume.inc"

_Static_assert(MEM_TRAP+4*(FREE_POOL-ALLOC_PAGES)+2<=HANDLE_TRAP &&
               HANDLE_TRAP+2<=RT_TRAP, "handle trap overlaps service thunks");

/* Immutable loaded image metadata and, when selected, one fixed volume.
 * No protocol installation, guest driver delegation, or host pointers. */
static uint64_t handle_protocol(const SkrMachine *m,const SkrX64MmuConfig *pg,
                                const SkrPe64Image *image,const ProbeVolume *volume,const uint64_t *v) {
    uint8_t guid[16];
    if ((v[1]!=IMG_HANDLE && !(volume && v[1]==VOLUME_HANDLE)) || !trace_read(m,pg,image,v[2],guid,sizeof guid) ||
        !span(m,pg,v[8],8,1) || overlap(v[2],sizeof guid,v[8],8)) return SKR_EFI_INVALID;
    uint64_t interface=0;
    if (v[1]==IMG_HANDLE && !memcmp(guid,skr_uefi_x64_loaded_image_guid,sizeof guid))
        interface=IMG_INTERFACE;
    if (v[1]==VOLUME_HANDLE && !memcmp(guid,block_guid,sizeof guid)) interface=VOLUME_RECORD;
    if (v[1]==VOLUME_HANDLE && !memcmp(guid,path_guid,sizeof guid)) interface=VOLUME_PATH;
    if (!interface) return UINT64_C(0x8000000000000003); /* EFI_UNSUPPORTED */
    return store(m,pg,v[8],interface,8) ? 0 : SKR_EFI_INVALID;
}

/* Cheap diagnostics for comparing identical runs, not a MAC. */
static uint64_t fold(uint64_t h,const void *bytes,size_t n) {
    const uint8_t *p=bytes;
    for (size_t j=0;j<n;++j) h=(h^p[j])*UINT64_C(1099511628211);
    return h;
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

static int probe(const SkrPe64Image *image,SkrX64RunMode mode,const ProbeVolume *volume) {
    uint8_t tables[3*PAGE]={0}, code[PAGE]={0}, data[PAGE]={0};
    uint8_t stack[STACK_SIZE]={0}, image_interface[PAGE]={0};
    static uint8_t arena_bytes[ARENA_BYTES];
    SkrEfiArena arena,pool;
    if (!skr_efi_arena_init(&arena,ARENA,ARENA_PAGES) ||
        !skr_efi_arena_init(&pool,POOL_BASE,POOL_PAGES)) return 2;
    SkrMachine machine={0}; SkrX64Lapic lapic={0};
    const unsigned r=SKR_MACHINE_READ,w=SKR_MACHINE_WRITE,x=SKR_MACHINE_EXECUTE;
    put(tables,PT+PAGE+3);
    put(tables+PAGE,PT+PAGE*2+3);
    for (unsigned i=0;i<((ARENA+ARENA_BYTES+0x1fffffu)/0x200000u);++i) put(tables+PAGE*2+i*8,i*UINT64_C(0x200000)+0x83);
    if (!skr_uefi_x64_loaded_image(DATA,IMAGE,image->size,image_interface) ||
        !map(&machine,IMG_INTERFACE,image_interface,volume ? PAGE : SKR_UEFI_X64_LOADED_IMAGE_BYTES,r) ||
        !map(&machine,PT,tables,sizeof tables,r|w) ||
        !map(&machine,STACK,stack,sizeof stack,r|w) ||
        !map(&machine,STUB,code,sizeof code,r|x) ||
        !map(&machine,DATA,data,sizeof data,r|w) ||
        !map(&machine,ARENA,arena_bytes,sizeof arena_bytes,r|w) ||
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
    uint64_t runtime[SKR_UEFI_X64_RUNTIME_SLOT_COUNT];
    const SkrUefiX64SystemPointers pointers={
        .vendor=DATA+0x400,.runtime_services=DATA+RT_TABLE,.boot_services=DATA+0x200,
        .con_out_handle=DATA+0x710,.con_out=DATA+TEXT,
        .stderr_handle=DATA+0x710,.stderr_protocol=DATA+TEXT
    };
    SkrUefiX64Entry entry;
    if (!skr_uefi_x64_prepare_services(STUB,code,slots)) return 4;
    if (volume) {
        if (!fill_volume(volume,code,image_interface)) return 4;
        put(image_interface+24,VOLUME_HANDLE);
    }
    for (unsigned j=ALLOC_PAGES;j<=FREE_POOL;++j) {
        const unsigned off=MEM_TRAP+(j-ALLOC_PAGES)*4;
        slots[j]=STUB+off; code[off]=0xf4; code[off+1]=0xc3;
    }
    slots[SKR_UEFI_X64_BS_HANDLE_PROTOCOL]=STUB+HANDLE_TRAP;
    code[HANDLE_TRAP]=0xf4; code[HANDLE_TRAP+1]=0xc3;
    for (unsigned j=0;j<SKR_UEFI_X64_RUNTIME_SLOT_COUNT;++j) {
        const unsigned off=RT_TRAP+j*2;
        runtime[j]=STUB+off; code[off]=0xf4; code[off+1]=0xf4;
    }
    if (!skr_uefi_x64_runtime_table(runtime,data+RT_TABLE) ||
        !skr_uefi_x64_boot_table(slots,data+0x200) || !skr_uefi_x64_system_table(&pointers,data) ||
        !skr_uefi_x64_prepare_entry(IMG_HANDLE,DATA,STACK+STACK_SIZE,RETURN,&entry))
        return 4;
    for (unsigned j=0;j<9;++j) put(data+TEXT+j*8,STUB);
    put(data+TEXT+8,STUB+TEXT_CODE); /* OutputString */
    put(data+TEXT+72,DATA+TEXT_MODE);
    data[TEXT_MODE]=1; /* MaxMode, then Mode=0 */
    data[TEXT_MODE+8]=7; /* Attribute */
    data[TEXT_MODE+20]=1; /* CursorVisible */
    memcpy(code+TEXT_CODE,output_string,sizeof output_string);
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
    SkrX64RunStatus status;
    size_t instructions=0, blocks=0;
    unsigned calls[7]={0}, failures[7]={0}, count=0, work_slices=0, handle_calls=0, handle_errors=0, volume_calls=0, volume_errors=0;
    for (;;) {
        status=skr_x64_run_system(&machine,&pg,&config,IMAGE,STUB+PAGE-IMAGE,
                                 &state,200000-instructions,mode,&result);
        instructions+=result.instructions; blocks+=result.native_blocks;
        if (status==SKR_X64_RUN_BUDGET_EXHAUSTED && ++work_slices<=8 && instructions<200000)
            continue; /* REP work quantum: bounded extra slices, fixed retired cap. */
        if (status!=SKR_X64_RUN_HALTED || state.cr3!=PT || state.cs!=8 ||
            state.write_protect!=1 || state.nx_enabled!=0 || state.cr4!=skr_x64_mmu_read_cr4(&pg) ||
            state.page_fault_active) break;
        if (state.rip>=STUB+RT_TRAP+1 &&
            state.rip<STUB+RT_TRAP+2*SKR_UEFI_X64_RUNTIME_SLOT_COUNT &&
            (state.rip-STUB-RT_TRAP)%2==1) {
            const unsigned slot=(unsigned)((state.rip-STUB-RT_TRAP-1)/2);
            printf("runtime-trap slot=%u action=stop-before-return\n",slot);
            if (slot==SKR_UEFI_X64_RT_GET_VARIABLE)
                trace_get_variable(&machine,&pg,image,state.registers);
            break;
        }
        if (state.rip==STUB+HANDLE_TRAP+1) {
            if (++count>512 || instructions>=200000) break;
            ++handle_calls;
            state.registers[0]=handle_protocol(&machine,&pg,image,volume,state.registers);
            if (state.registers[0]) ++handle_errors;
            state.halted=0;
            continue;
        }
        if (volume && state.rip>=STUB+VOLUME_TRAP+1 && state.rip<=STUB+VOLUME_TRAP+13 &&
            (state.rip-STUB-VOLUME_TRAP)%4==1) {
            if (++count>512 || instructions>=200000) break;
            ++volume_calls;
            unsigned slot=(unsigned)((state.rip-STUB-VOLUME_TRAP-1)/4);
            state.registers[0]=volume_call(volume,&machine,&pg,slot,state.registers);
            if (state.registers[0]) ++volume_errors;
            state.halted=0;
            continue;
        }
        if (state.rip<STUB+MEM_TRAP+1 || state.rip>STUB+MEM_TRAP+1+4*(FREE_POOL-ALLOC_PAGES) ||
            (state.rip-STUB-MEM_TRAP-1)%4!=0 || ++count>512 || instructions>=200000) break;
        const unsigned slot=(unsigned)((state.rip-STUB-MEM_TRAP-1)/4)+ALLOC_PAGES;
        ++calls[slot];
        uint64_t rc=memory_call(&machine,&pg,&arena,&pool,slot,state.registers);
        if (rc) ++failures[slot];
        state.registers[0]=rc;
        state.halted=0;
    }
    printf("handle-calls=%u errors=%u\n",handle_calls,handle_errors);
    if (volume) printf("volume-calls=%u errors=%u\n",volume_calls,volume_errors);
    result.instructions=instructions; result.native_blocks=blocks;
    printf("memory-calls=%u/%u/%u/%u/%u errors=%u/%u/%u/%u/%u map-key=%" PRIu64 "\n",
           calls[2],calls[3],calls[4],calls[5],calls[6],failures[2],failures[3],failures[4],failures[5],failures[6],arena.key+pool.key-1);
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
    if (state.rip==0 && inside(state.registers[4],8,STACK,STACK_SIZE)) {
        uint64_t retpc=0;
        if (skr_machine_read_le(&machine,state.registers[4],8,&retpc)==SKR_MACHINE_OK &&
            retpc>=IMAGE+16 && retpc-IMAGE<=image->size) {
            printf("null-call-return=0x%" PRIx64 " preceding-image-bytes=",retpc);
            for (size_t j=(size_t)(retpc-IMAGE-16);j<(size_t)(retpc-IMAGE);++j)
                printf("%02x",image->bytes[j]);
            putchar('\n');
        }
    }
    uint64_t sum=UINT64_C(14695981039346656037);
    sum=fold(sum,tables,sizeof tables);
    sum=fold(sum,stack,sizeof stack);
    sum=fold(sum,data,sizeof data);
    sum=fold(sum,image_interface,volume ? PAGE : SKR_UEFI_X64_LOADED_IMAGE_BYTES);
    sum=fold(sum,arena_bytes,sizeof arena_bytes);
    sum=fold(sum,arena.owner,sizeof arena.owner);
    sum=fold(sum,pool.owner,sizeof pool.owner);
    for (size_t j=0;j<image->section_count;++j) {
        const SkrPe64Section *section=image->sections+j;
        if (section->permissions&SKR_PE64_SECTION_WRITE)
            sum=fold(sum,section->bytes,section->size);
    }
    printf("guest-ram-fnv1a=%016" PRIx64 " lapic-fnv1a=%016" PRIx64 "\n",
           sum,fold(UINT64_C(14695981039346656037),&lapic,sizeof lapic));
    printf("guest-rflags=%016" PRIx64 " defined=%016" PRIx64 " gprs=",
           state.rflags,state.defined_flags);
    for (unsigned j=0;j<16;++j) printf("%s%016" PRIx64,j?",":"",state.registers[j]);
    putchar('\n');
    uint64_t captured=0;
    for (unsigned j=0;j<8;++j) captured|=(uint64_t)data[CAPTURE+j]<<(8*j);
    if (captured>CAPACITY) return 5;
    printf("guest-console[%zu]=", (size_t)captured);
    for (size_t j=0;j<(size_t)captured;++j) {
        const unsigned byte=data[CAPTURE+8+j];
        if (byte>=0x20 && byte<0x7f && byte!=0x5c) putchar((int)byte);
        else printf("\\x%02x",byte);
    }
    putchar('\n');
    return status==SKR_X64_RUN_HALTED && state.rip==RETURN+1 ? 0 : 10;
}

int main(int argc,char **argv) {
    int next=2, native=0;
    ProbeVolume media={0};
    if (argc>next && !strcmp(argv[next],"native")) {
        ++next;native=1;
    }
    if (argc<2 || (argc!=next && (argc!=next+2 || strcmp(argv[next],"--volume")))) {
        fprintf(stderr,"usage: %s BOOTX64.EFI [native] [--volume diskimage]\n",argv[0]);
        return 1;
    }
    if (native && skr_native_code_capability()==SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        fputs("native AArch64 unavailable on this host\n",stderr);
        return 2;
    }
    if (argc==next+2 && !load_volume(argv[next+1],&media)) {
        fputs("invalid read-only primary GPT fixture (partition 1)\n",stderr);
        return 2;
    }
    SkrPe64Image image={0};
    const SkrPe64Status status=load(argv[1],&image);
    printf("efi-load=%s base=0x%" PRIx64 " entry=0x%" PRIx64 " sections=%zu\n",
           skr_pe64_status_name(status),image.base,image.entry,image.section_count);
    const int ret=status==SKR_PE64_OK
        ? probe(&image,native ? SKR_X64_RUN_NATIVE : SKR_X64_RUN_REFERENCE,media.image ? &media : NULL) : 3;
    free(media.image);
    skr_pe64_free(&image);
    return ret;
}
