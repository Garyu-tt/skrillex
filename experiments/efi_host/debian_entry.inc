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

static int first_entry(SkrMachine *map, const SkrPe64Image *image,
                       const SkrX64MmuConfig *paging, uint8_t *services) {
    enum { TABLE=0x5000, THUNK=0x6000, END=THUNK+8, LOADED_IMAGE=TABLE+512,
           CON_OUT=TABLE+640, OUTPUT_THUNK=THUNK+7, BUDGET=128 };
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
        .registers={[1]=0x10000,[2]=TABLE,[4]=0x8000-40}};
    size_t retired=0;
    for (unsigned step=0; step<BUDGET; ++step) {
        if (state.rip<image->code_start || state.rip-image->code_start>=image->code_size) {
            if (state.rip==THUNK+3) puts("Entry service boundary: OpenProtocol (not dispatched)");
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
            }
            return 0;
        }
    }
    printf("Entry stop: retired=%zu RIP=0x%" PRIx64 " step budget exhausted\n",retired,state.rip);
    return 0;
}
