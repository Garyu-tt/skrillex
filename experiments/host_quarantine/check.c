/* Host-only single-instruction isolation probe for libx86emu 3.5. */
#include <x86emu.h>
#include "skrillex/machine.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    SkrMachine bus;
    unsigned stores, denied;
    u32 bad_address;
} Trial;

static unsigned memory(x86emu_t *e,u32 address,u32 *value,unsigned type) {
    Trial *t=e->_private;
    unsigned width=type&255, op=type&~255u;
    if (!t->denied && width<=2) {
        unsigned n=1u<<width;
        if (op==X86EMU_MEMIO_W) {
            uint8_t *p;
            if (!skr_machine_ram_write_span(&t->bus,address,n,&p)) {
                for (unsigned i=0;i<n;i++) p[i]=(uint8_t)(*value>>(8*i));
                t->stores++;
                return 0;
            }
        } else if (op==X86EMU_MEMIO_R || op==X86EMU_MEMIO_X) {
            const uint8_t *p;
            if (!skr_machine_ram_span(&t->bus,address,n,
                    op==X86EMU_MEMIO_X?SKR_MACHINE_EXECUTE:SKR_MACHINE_READ,&p)) {
                *value=0;
                for (unsigned i=0;i<n;i++) *value|=(u32)p[i]<<(8*i);
                return 0;
            }
        }
    }
    if (!t->denied) t->bad_address=address;
    t->denied=1;
    x86emu_stop(e);
    return 1;
}

static void fixture(int multi) {
    /* First instruction writes the first byte. Second is either another
     * MOV immediately outside RAM, or PUSHAD with only one push in RAM. */
    uint8_t code[]={0xc6,5,0,0x30,0,0,0x44,0xc6,5,1,0x30,0,0,0x99,0x90};
    if (multi) code[7]=0x60;
    uint8_t rom_before[sizeof code], guarded[]={0xc3,0xa5,0xa5,0xa5,0xa5,0x5a};
    size_t size=multi?4:1;
    memcpy(rom_before,code,sizeof code);
    x86emu_t *live=x86emu_new(0,0);
    assert(live);
    live->x86.R_CS=8; live->x86.R_CS_BASE=0; live->x86.R_CS_LIMIT=0xffffffff;
    live->x86.R_CS_ACC=0xc9b; live->x86.R_SS_ACC=0xc93;
    live->x86.R_SS_LIMIT=live->x86.R_DS_LIMIT=0xffffffff;
    live->x86.R_EIP=0x1000; live->x86.R_CR0=0x33;
    live->x86.R_ESP=0x3004; live->x86.R_EAX=0x12345678;
    x86emu_set_memio_handler(live,memory);
    for (unsigned step=0;step<2;step++) {
        x86emu_regs_t before;
        memcpy(&before,&live->x86,sizeof before);
        u64 msr[X86EMU_MSRS]; unsigned char perm[X86EMU_MSRS];
        memcpy(msr,before.msr,sizeof msr); memcpy(perm,before.msr_perm,sizeof perm);
        uint8_t old[sizeof guarded], shadow[4];
        memcpy(old,guarded,sizeof guarded); memcpy(shadow,guarded+1,size);
        Trial t={0};
        assert(!skr_machine_map_ram(&t.bus,0x1000,code,sizeof code,SKR_MACHINE_READ|SKR_MACHINE_EXECUTE));
        assert(!skr_machine_map_ram(&t.bus,0x3000,shadow,size,SKR_MACHINE_READ|SKR_MACHINE_WRITE));
        x86emu_t *trial=x86emu_clone(live);
        assert(trial && trial->x86.msr!=live->x86.msr && trial->x86.msr_perm!=live->x86.msr_perm);
        trial->_private=&t;
        trial->max_instr=trial->x86.R_TSC+1;
        unsigned status=x86emu_run(trial,X86EMU_RUN_MAX_INSTR);
        /* No live writes while the trial is running, including via aliased pointers. */
        assert(!memcmp(&before,&live->x86,sizeof before) && !memcmp(msr,live->x86.msr,sizeof msr));
        assert(!memcmp(perm,live->x86.msr_perm,sizeof perm) && !memcmp(old,guarded,sizeof old));
        assert(!memcmp(code,rom_before,sizeof code));
        if (!step) {
            assert(status==X86EMU_RUN_MAX_INSTR && !t.denied && t.stores==1 && shadow[0]==0x44);
            assert(trial->x86.R_EIP==0x1007);
            trial->_private=NULL;
            memcpy(guarded+1,shadow,size);
            x86emu_done(live); live=trial;
        } else {
            assert(t.denied && t.stores==(unsigned)multi && t.bad_address==(multi?0x2ffc:0x3001));
            if (multi) assert(!memcmp(shadow,"\x78\x56\x34\x12",4));
            x86emu_done(trial);
            assert(!memcmp(&before,&live->x86,sizeof before) && !memcmp(msr,live->x86.msr,sizeof msr));
            assert(!memcmp(perm,live->x86.msr_perm,sizeof perm) && !memcmp(old,guarded,sizeof old));
            printf("%s: denied=%08x staged=%u live_eip=%08x live_esp=%08x committed=%02x ROM/CPU/RAM unchanged\n",
                   multi?"PUSHAD":"MOV",t.bad_address,t.stores,live->x86.R_EIP,live->x86.R_ESP,guarded[1]);
        }
    }
    x86emu_done(live);
}
int main(void) { fixture(0); fixture(1); return 0; }
