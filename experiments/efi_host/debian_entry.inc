/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Private to the optional Linux reference-run target. */
#include "skrillex/x64_run.h"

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

/* Observe guest RAM without performing an EFI service or setting paging A/D. */
static int observe_span(const SkrMachine *map, const SkrX64MmuConfig *paging,
                        uint64_t linear, size_t size, uint8_t *out) {
    const SkrX64MmuAccess access = out ? SKR_X64_MMU_READ : SKR_X64_MMU_WRITE;
    const unsigned permission = out ? SKR_MACHINE_READ : SKR_MACHINE_WRITE;
    if (!linear || !size || linear > UINT64_MAX - (size - 1)) return 0;
    for (size_t i = 0; i < size; ++i) {
        SkrX64MmuResult walked;
        const uint8_t *byte;
        if (skr_x64_mmu_probe(map, paging, linear+i, access, 3, &walked) ||
            skr_machine_ram_span(map, walked.physical_address, 1, permission, &byte)) return 0;
        if (out) out[i] = *byte;
    }
    return 1;
}

static uint64_t observed_le(const uint8_t *bytes, unsigned size) {
    uint64_t value = 0;
    for (unsigned i = 0; i < size; ++i) value |= (uint64_t)bytes[i] << (8*i);
    return value;
}

/* This fixture reports matching request bytes only. It never dispatches
   GetVariable or supplies trust state when RuntimeServices is missing. */
static void observe_secure_boot_query(const SkrMachine *map, const SkrX64MmuConfig *paging,
                                      const SkrX64SystemState *state) {
    static const uint8_t name[]={'S',0,'e',0,'c',0,'u',0,'r',0,'e',0,'B',0,'o',0,'o',0,'t',0,0,0};
    static const uint8_t global[]={
        0x61,0xdf,0xe4,0x8b,0xca,0x93,0xd2,0x11,0xaa,0x0d,0,0xe0,0x98,3,0x2b,0x8c
    };
    uint8_t variable[sizeof name], guid[sizeof global], size[8], arg5[8];
    /* The call operand faulted before entering the callee: the fifth
       argument is after the caller's 32-byte home area, before any push. */
    uint64_t rsp=state->registers[4];
    if (rsp>UINT64_MAX-32 ||
        !observe_span(map,paging,state->registers[1],sizeof variable,variable) ||
        memcmp(variable,name,sizeof name) ||
        !observe_span(map,paging,state->registers[2],sizeof guid,guid) ||
        memcmp(guid,global,sizeof global) ||
        !observe_span(map,paging,state->registers[9],sizeof size,size) ||
        !observe_span(map,paging,rsp+32,sizeof arg5,arg5)) return;
    printf("Entry runtime query: SecureBoot global GUID size=%" PRIu64 " attrs_arg=%s data_arg=%s (not dispatched)\n",
           observed_le(size,sizeof size),state->registers[8]?"present":"null",
           observed_le(arg5,sizeof arg5)?"present":"null");
}

/* The pinned reference profile provides read-only LoadedImage and one
   headless console error. Other requests stop before changing guest state. */
#define SKR_REF_EFI_INVALID_PARAMETER UINT64_C(0x8000000000000002)
static int open_reference_protocol(const SkrMachine *map, const SkrX64MmuConfig *paging,
                             const SkrPe64Image *image, SkrX64SystemState *state,
                             uint64_t image_handle, uint64_t loaded_image, uint64_t *return_pc) {
    static const uint8_t protocol[] = {
        0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b
    };
    static const uint8_t text_input_ex[] = {
        0x34,0x75,0x9e,0xdd,0x62,0x77,0x98,0x46,0x8c,0x14,0xf5,0x85,0x17,0xa6,0x25,0xaa
    };
    uint8_t guid[sizeof protocol], stack_args[12], ret[8];
    const uint64_t rsp = state->registers[4], out = state->registers[8];
    if ((state->cr3_loaded && state->cr3!=paging->cr3) ||
        state->registers[9]!=image_handle ||
        rsp > UINT64_MAX-52 || !out || out > UINT64_MAX-7 ||
        (out <= rsp+7 && rsp <= out+7) ||
        !observe_span(map,paging,state->registers[2],sizeof guid,guid) ||
        !observe_span(map,paging,rsp+40,sizeof stack_args,stack_args) ||
        observed_le(stack_args,8) || observed_le(stack_args+8,4)!=2 ||
        !observe_span(map,paging,rsp,sizeof ret,ret)) return 0;
    const uint64_t resume=observed_le(ret,8);
    if (resume<image->code_start || resume-image->code_start>=image->code_size ||
        !observe_span(map,paging,out,8,NULL)) return 0;
    if (!state->registers[1] && !memcmp(guid,text_input_ex,sizeof guid)) {
        /* No ConsoleIn handle is installed. OpenProtocol rejects the NULL
           Handle; do not invent a console or write an interface pointer. */
        state->registers[0]=SKR_REF_EFI_INVALID_PARAMETER;
        *return_pc=resume;
        return 1;
    }
    if (state->registers[1]!=image_handle || memcmp(guid,protocol,sizeof guid)) return 0;
    SkrX64MmuResult walked;
    /* This bounded reference runner uses a prevalidated identity map. Refuse
       any different mapping rather than performing a partial guest write. */
    for (unsigned i=0; i<8; ++i) {
        if (skr_x64_mmu_probe(map,paging,out+i,SKR_X64_MMU_WRITE,3,&walked) ||
            walked.physical_address!=out+i) return 0;
    }
    if (skr_machine_write_le(map,out,8,loaded_image)) return 0;
    state->registers[0]=0; /* EFI_SUCCESS */
    *return_pc=resume;
    return 1;
}

/* Handle the fixture's first page and pool requests through the existing
   pre-backed RW/NX registry. The second exact-address reservation registers
   ownership only; it does not make the arena executable. */
static int allocate_reference(const SkrMachine *map, const SkrX64MmuConfig *paging,
                                    const SkrPe64Image *image, SkrX64SystemState *state,
                                    SkrEfiPages *pages, unsigned slot, int exact,
                                    uint64_t *return_pc, uint64_t *address) {
    uint8_t ret[8], maximum[8];
    const int pool=slot==SKR_EFI_ALLOCATE_POOL_SLOT;
    const uint64_t rsp=state->registers[4], out=state->registers[pool?8:9];
    if (pool ? (state->registers[1]!=2 || state->registers[2]!=24) :
        exact ? (state->registers[1]!=2 || state->registers[2]!=1 || state->registers[8]!=8192) :
        (state->registers[1]!=1 || state->registers[2]!=2 || state->registers[8]!=6)) return 0;
    if ((state->cr3_loaded && state->cr3!=paging->cr3) ||
        rsp>UINT64_MAX-7 || out>UINT64_MAX-7 || (out<=rsp+7 && rsp<=out+7) ||
        !observe_span(map,paging,rsp,8,ret) || !observe_span(map,paging,out,8,maximum) ||
        !observe_span(map,paging,out,8,NULL) || (!pool && observed_le(maximum,8)!=(exact?UINT64_C(0x410000):UINT32_MAX))) return 0;
    const uint64_t resume=observed_le(ret,8);
    if (resume<image->code_start || resume-image->code_start>=image->code_size) return 0;
    for (unsigned i=0; i<8; ++i) {
        SkrX64MmuResult walked;
        if (skr_x64_mmu_probe(map,paging,out+i,SKR_X64_MMU_WRITE,3,&walked) ||
            walked.physical_address!=out+i ||
            skr_x64_mmu_probe(map,paging,out+i,SKR_X64_MMU_READ,3,&walked) ||
            walked.physical_address!=out+i) return 0;
    }
    /* The exact-address ABI already contains the requested address in the
       caller's slot. Verify ownership, not just success and that address. */
    const uint64_t key=pages->key, arena_address=observed_le(maximum,8);
    uint64_t first=0;
    if (exact) {
        if (arena_address<pages->base) return 0;
        first=(arena_address-pages->base)/SKR_EFI_PAGE_BYTES;
        if (first>=pages->count || 8192>pages->count-first) return 0;
        for (uint64_t n=first; n<first+8192; ++n)
            if (pages->allocated[n]) return 0;
    }
    state->registers[0]=skr_efi_call_page_service(pages,slot,state->registers);
    if (exact && !state->registers[0]) {
        if (pages->key!=key+1) return 0;
        for (uint64_t n=first; n<first+8192; ++n)
            if (!pages->allocated[n]) return 0;
        puts("Exact arena ownership verified: 8192 pages");
    }
    *return_pc=resume;
    *address=0;
    if (!state->registers[0] && skr_machine_read_le(map,out,8,address)) return 0;
    return 1;
}

/* Only the first pinned arena query is dispatched; this is not the complete
   firmware memory map and is not suitable for ExitBootServices. */
static int reference_memory_map(const SkrMachine *map, const SkrX64MmuConfig *paging,
                                const SkrPe64Image *image, SkrX64SystemState *state,
                                SkrEfiPages *pages, uint64_t *return_pc, uint64_t *map_bytes) {
    uint8_t ret[8], capacity[8], version[8];
    const uint64_t rsp=state->registers[4], size=state->registers[1], buffer=state->registers[2];
    if ((state->cr3_loaded && state->cr3!=paging->cr3) || rsp>UINT64_MAX-48 ||
        buffer!=pages->base || !observe_span(map,paging,rsp,8,ret) ||
        !observe_span(map,paging,rsp+40,8,version) ||
        !observe_span(map,paging,size,8,capacity) || observed_le(capacity,8)!=12288) return 0;
    const uint64_t resume=observed_le(ret,8);
    if (resume<image->code_start || resume-image->code_start>=image->code_size) return 0;
    const uint64_t out[]={size,buffer,state->registers[8],state->registers[9],observed_le(version,8)};
    const size_t lengths[]={8,12288,8,8,4};
    for (unsigned n=0; n<5; ++n) {
        if (!out[n] || out[n]>UINT64_MAX-(lengths[n]-1)) return 0;
        const uint64_t last=out[n]+lengths[n]-1;
        if (out[n]<=rsp+47 && rsp<=last) return 0;
        for (unsigned k=0; k<n; ++k)
            if (out[n]<=out[k]+lengths[k]-1 && out[k]<=last) return 0;
        if (!observe_span(map,paging,out[n],lengths[n],NULL)) return 0;
        for (size_t i=0; i<lengths[n]; ++i) {
            SkrX64MmuResult walked;
            if (skr_x64_mmu_probe(map,paging,out[n]+i,SKR_X64_MMU_WRITE,3,&walked) ||
                walked.physical_address!=out[n]+i) return 0;
        }
    }
    state->registers[0]=skr_efi_get_memory_map(pages,out[0],out[1],out[2],out[3],out[4]);
    *return_pc=resume;
    *map_bytes=0;
    if (!state->registers[0]) {
        uint64_t key,stride,revision;
        if (skr_machine_read_le(map,size,8,map_bytes) || *map_bytes!=120 ||
            skr_machine_read_le(map,out[2],8,&key) || key!=pages->key ||
            skr_machine_read_le(map,out[3],8,&stride) || stride!=40 ||
            skr_machine_read_le(map,out[4],4,&revision) || revision!=1) return 0;
        const uint64_t counts[]={6,1,pages->count-7};
        uint64_t base=pages->base;
        for (unsigned i=0; i<3; ++i) {
            uint64_t type,address,count,desc=buffer+i*stride;
            if (skr_machine_read_le(map,desc,4,&type) || type!=(i==2?7u:2u) ||
                skr_machine_read_le(map,desc+8,8,&address) || address!=base ||
                skr_machine_read_le(map,desc+24,8,&count) || count!=counts[i]) return 0;
            base+=count*PAGE;
        }
    }
    return 1;
}

/* Release only the two observed, previously backed allocations. The
   original pool page and the original six LoaderData pages are distinct. */
static int reference_release(const SkrMachine *map, const SkrX64MmuConfig *paging,
                             SkrX64SystemState *state, SkrEfiPages *pages,
                             unsigned slot, uint64_t *return_pc) {
    uint8_t ret[8], before[SKR_EFI_MAX_PAGES];
    const int pool=slot==SKR_EFI_FREE_POOL_SLOT;
    const unsigned first=pool?6:0, count=pool?1:6;
    const uint64_t resume=pool?0x16565:0x16519;
    if ((state->cr3_loaded && state->cr3!=paging->cr3) ||
        pages->base!=0x400000 || pages->count!=SKR_EFI_MAX_PAGES ||
        state->registers[1]!=pages->base+first*PAGE ||
        (!pool && state->registers[2]!=count) ||
        !observe_span(map,paging,state->registers[4],8,ret) ||
        observed_le(ret,8)!=resume) {
        puts("Entry release rejected: unexpected arguments or return context");
        return 0;
    }
    memcpy(before,pages->allocated,sizeof before);
    const unsigned owner=pool?SKR_EFI_OWNER_POOL:SKR_EFI_OWNER_PAGE;
    for (unsigned i=first;i<first+count;++i) if (before[i]!=owner) {
        puts("Entry release rejected: unexpected allocation owner");
        return 0;
    }
    const uint64_t key=pages->key;
    state->registers[0]=skr_efi_call_page_service(pages,slot,state->registers);
    if (state->registers[0]) {
        printf("Entry release rejected: EFI status=0x%" PRIx64 "\n",state->registers[0]);
        return 0;
    }
    if (pages->key!=key+1) {
        puts("Entry release rejected: map key postcondition");
        return 0;
    }
    memset(before+first,0,count);
    if (memcmp(before,pages->allocated,sizeof before)) {
        puts("Entry release rejected: ownership postcondition");
        return 0;
    }
    *return_pc=resume;
    return 1;
}

/* The physical code dump is only an operand witness when the prepared
   guest execution mapping still resolves every opcode byte identically. */
static int reference_call_site(const SkrMachine *map, const SkrX64MmuConfig *paging,
                               const SkrX64SystemState *state, uint64_t pc,
                               SkrX64MmuConfig *active) {
    if ((state->cr3_loaded && state->cr3!=paging->cr3) || pc>UINT64_MAX-3 ||
        !state->segments_loaded || (state->cs&3)!=3) return 0;
    *active=*paging;
    if (state->mmu_controls_loaded) {
        if (state->write_protect>1 || state->nx_enabled>1 ||
            (state->nx_enabled && !paging->nx_enabled) ||
            (state->cr0_extra_flags & ~SKR_X64_CR0_EXTRA_FLAGS)) return 0;
        active->write_protect=state->write_protect;
        active->nx_enabled=state->nx_enabled;
        active->cr0_extra_flags=state->cr0_extra_flags;
    } else {
        active->write_protect=!!paging->write_protect;
        active->nx_enabled=!!paging->nx_enabled;
    }
    if (skr_x64_mmu_load_cr4(active,state->cr4_loaded?state->cr4:skr_x64_mmu_read_cr4(paging))) return 0;
    for (unsigned i=0;i<4;++i) {
        SkrX64MmuResult walked;
        if (skr_x64_mmu_probe(map,active,pc+i,SKR_X64_MMU_EXECUTE,3,&walked) ||
            walked.physical_address!=pc+i) return 0;
    }
    return 1;
}

static int first_entry(SkrMachine *map, const SkrPe64Image *image,
                       const SkrX64MmuConfig *paging, uint8_t *services, int extended, SkrEfiPages *pages) {
    enum { TABLE=0x5000, THUNK=0x6000, END=THUNK+8, LOADED_IMAGE=TABLE+512, IMAGE_HANDLE=0x10000,
           CON_OUT=TABLE+640, OUTPUT_THUNK=THUNK+7 };
    const unsigned budget=extended==2?4096:(extended?1024:128);
    uint8_t *tables=services, *thunks=services+PAGE, *stack=services+2*PAGE;
    const unsigned bs = 128;
    put(tables+64,8,CON_OUT);
    put(tables+(CON_OUT-TABLE)+8,8,OUTPUT_THUNK);
    thunks[7] = 0xc3;
    put(tables+96,8,TABLE+bs);
    for (unsigned i = 0; i < 3; ++i) {
        put(tables+bs+40+8*i,8,THUNK+i);
        thunks[i] = 0xc3;
    }
    put(tables+bs+0x118,8,THUNK+3);
    thunks[3] = 0xc3;
    put(tables+bs+SKR_EFI_ALLOCATE_POOL_SLOT,8,THUNK+5);
    put(tables+bs+SKR_EFI_FREE_POOL_SLOT,8,THUNK+6);
    thunks[5] = thunks[6] = 0xc3;
    uint8_t *loaded = tables + (LOADED_IMAGE - TABLE);
    put(loaded,4,0x1000);
    put(loaded+16,8,TABLE);
    put(loaded+64,8,image->base);
    put(loaded+72,8,image->size);
    put(loaded+80,4,1); /* EfiLoaderCode */
    put(loaded+84,4,2); /* EfiLoaderData */
    header(tables,UINT64_C(0x5453595320494249),120);
    header(tables+bs,UINT64_C(0x56524553544f4f42),376);
    /* User code/data descriptors for the System runner's CPL3 profile. */
    put(tables+1024+8,8,UINT64_C(0x00affa000000ffff) | (UINT64_C(1)<<40));
    put(tables+1024+16,8,UINT64_C(0x00cff2000000ffff) | (UINT64_C(1)<<40));
    put(stack+PAGE-40,8,END);
    SkrX64Lapic lapic={0};
    /* System requires its local APIC on the guest physical bus. It has no guest PTE. */
    if (skr_x64_lapic_map(&lapic,map,SKR_X64_LAPIC_BASE)) return 1;
    SkrX64SystemConfig sys={.lapic=&lapic,.idt={.gdtr_loaded=1,.gdtr_base=TABLE+1024,.gdtr_limit=23}};
    SkrX64SystemState state={.rip=image->entry,.cs=11,.ss=19,.segments_loaded=1,
        .rflags=2,.defined_flags=SKR_X64_SYSTEM_DEFINED_FLAGS,
        .registers={[1]=IMAGE_HANDLE,[2]=TABLE,[4]=0x8000-40}};
    size_t retired=0;
    int allocated=0, pooled=0, described=0, exact_allocated=0, second_pooled=0, released=0, pool_released=0;
    for (unsigned step=0; step<budget; ++step) {
        if (state.rip<image->code_start || state.rip-image->code_start>=image->code_size) {
            uint64_t resume,address=0;
            const uint64_t service=state.rip;
            /* AllocateMaxAddress bounds the end of the range; it need not select
               the highest fitting range. Both services share the same arena. */
            const int exact=described && !exact_allocated;
            const int second_pool=exact_allocated && !second_pooled && state.registers[8]==0x7e28;
            const unsigned slot=(service==THUNK && (!allocated || exact))?SKR_EFI_ALLOCATE_PAGES_SLOT:
                (service==THUNK+5 && allocated && (!pooled || second_pool))?SKR_EFI_ALLOCATE_POOL_SLOT:0;
            const int release_pages=service==THUNK+1 && extended==2 && second_pooled && !released;
            const int release_pool=service==THUNK+6 && extended==2 && released && !pool_released;
            if ((service==THUNK+3 &&
                 open_reference_protocol(map,paging,image,&state,IMAGE_HANDLE,LOADED_IMAGE,&resume)) ||
                (slot && allocate_reference(map,paging,image,&state,pages,slot,exact,&resume,&address)) ||
                (service==THUNK+2 && pooled && !described &&
                 reference_memory_map(map,paging,image,&state,pages,&resume,&address)) ||
                (release_pages &&
                 reference_release(map,paging,&state,pages,SKR_EFI_FREE_PAGES_SLOT,&resume)) ||
                (release_pool &&
                 reference_release(map,paging,&state,pages,SKR_EFI_FREE_POOL_SLOT,&resume))) {
                SkrX64RunResult result={0};
                SkrX64RunStatus rc=skr_x64_run_system(map,paging,&sys,service,1,
                                                       &state,1,SKR_X64_RUN_REFERENCE,&result);
                retired+=result.instructions;
                if ((rc!=SKR_X64_RUN_BUDGET_EXHAUSTED && rc!=SKR_X64_RUN_OK) ||
                    result.instructions!=1 || state.rip!=resume) {
                    printf("Entry firmware return stopped: %s\n",skr_x64_run_status_name(rc));
                    return 1;
                }
                if (service==THUNK) {
                    if (exact) exact_allocated=1;
                    else allocated=1;
                    printf("AllocatePages returned: status=0x%" PRIx64 " pages=%u address=0x%" PRIx64
                           " resume RIP=0x%" PRIx64 "\n",state.registers[0],exact?8192u:6u,address,state.rip);
                }else if (service==THUNK+5) {
                    if (pooled) {
                        second_pooled=1;
                        printf("Second ");
                    } else pooled=1;
                    printf("AllocatePool returned: status=0x%" PRIx64 " size=24 address=0x%" PRIx64
                           " resume RIP=0x%" PRIx64 "\n",state.registers[0],address,state.rip);
                }else if (service==THUNK+1) {
                    released=1;
                    printf("FreePages returned: address=0x400000 pages=6 resume RIP=0x%" PRIx64 "\n",state.rip);
                }else if (service==THUNK+6) {
                    pool_released=1;
                    printf("FreePool returned: address=0x406000 resume RIP=0x%" PRIx64 "\n",state.rip);
                }else if (service==THUNK+2) {
                    described=1;
                    printf("GetMemoryMap returned: status=0x%" PRIx64 " bytes=%" PRIu64
                           " resume RIP=0x%" PRIx64 "\n",state.registers[0],address,state.rip);
                }else if (state.registers[0]==SKR_REF_EFI_INVALID_PARAMETER)
                    printf("OpenProtocol returned EFI_INVALID_PARAMETER: no ConsoleIn, resume RIP=0x%" PRIx64 "\n",state.rip);
                else printf("OpenProtocol dispatched: LoadedImage, resume RIP=0x%" PRIx64 "\n",state.rip);
                continue;
            }
            /* Do not treat a failed recognized release as an ordinary stop. */
            if (release_pages || release_pool) {
                printf("Entry firmware release stopped: %s\n",release_pool?"FreePool":"FreePages");
                return 1;
            }
            if (state.rip==THUNK+3) {
                uint8_t guid[16];
                if ((!state.cr3_loaded || state.cr3==paging->cr3) &&
                    observe_span(map,paging,state.registers[2],sizeof guid,guid)) {
                    printf("OpenProtocol stopped (not dispatched), GUID bytes:");
                    for (unsigned i=0; i<sizeof guid; ++i) printf(" %02x",guid[i]);
                    putchar('\n');
                }else puts("OpenProtocol stopped (not dispatched), GUID unavailable");
            }
            if (state.rip==THUNK) puts("Entry service boundary: AllocatePages (not dispatched)");
            if (state.rip==THUNK+1) puts("Entry service boundary: FreePages (not dispatched)");
            if (state.rip==THUNK+5) puts("Entry service boundary: AllocatePool (not dispatched)");
            if (state.rip==THUNK+6) puts("Entry service boundary: FreePool (not dispatched)");
            if (state.rip==THUNK+2) puts("Entry service boundary: GetMemoryMap (not dispatched)");
            printf("Entry stop: retired=%zu RIP=0x%" PRIx64 " outside image code\n",retired,state.rip);
            return 0;
        }
        SkrX64RunResult result={0};
        SkrX64RunStatus rc=skr_x64_run_system(map,paging,&sys,image->code_start,image->code_size,
                                               &state,1,SKR_X64_RUN_REFERENCE,&result);
        retired+=result.instructions;
        if (rc!=SKR_X64_RUN_BUDGET_EXHAUSTED) {
            printf("Entry stop: retired=%zu RIP=0x%" PRIx64 " status=%s opcode=0x%x\n",
                   retired,result.guest_pc,skr_x64_run_status_name(rc),result.stop_opcode);
            const uint8_t *bytes;
            if (result.guest_pc >= image->code_start &&
                result.guest_pc-image->code_start+10 <= image->code_size &&
                !skr_machine_ram_span(map,result.guest_pc,10,SKR_MACHINE_EXECUTE,&bytes)) {
                printf("Guest code bytes:");
                for (unsigned i=0;i<10;++i) printf(" %02x",bytes[i]);
                putchar('\n');
                /* Match only the observed fixture CALL [R15+0x48]; this is
                   a read-only diagnostic, not general decoding or dispatch. */
                static const uint8_t call[] = {0x41,0xff,0x57,0x48};
                SkrX64MmuConfig active;
                if (extended==2 && pool_released && !memcmp(bytes,call,sizeof call) &&
                    reference_call_site(map,paging,&state,result.guest_pc,&active)) {
                    const uint64_t base=state.registers[15];
                    uint8_t target[8];
                    printf("Entry indirect call: R15=0x%" PRIx64 " offset=0x48",base);
                    if (base && base<=UINT64_MAX-0x48 &&
                        observe_span(map,&active,base+0x48,sizeof target,target))
                        printf(" target=0x%" PRIx64,observed_le(target,sizeof target));
                    else fputs(" target unavailable",stdout);
                    putchar('\n');
                    if (!base && state.rip==result.guest_pc && !result.instructions)
                        observe_secure_boot_query(map,&active,&state);
                }
            }
            return 0;
        }
    }
    printf("Entry stop: retired=%zu RIP=0x%" PRIx64 " step budget exhausted\n",retired,state.rip);
    return 0;
}
