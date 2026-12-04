/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Read-only diagnostics for the trusted-image probe. The runtime traps do not
 * return EFI status codes or fabricate variable values, especially trust state. */
enum { RT_TRAP=0x600, RT_TABLE=0x500, RT_NAME_UNITS=64 };
_Static_assert(MEM_TRAP+4*(FREE_POOL-ALLOC_PAGES)<RT_TRAP, "runtime overlaps memory thunks");
_Static_assert(STUB+RT_TRAP+2*SKR_UEFI_X64_RUNTIME_SLOT_COUNT<=RETURN, "runtime exceeds RX scratch");
_Static_assert(RT_TABLE+SKR_UEFI_X64_RUNTIME_BYTES<=0x700, "runtime overlaps handle scratch");

static int trace_read(const SkrMachine *m,const SkrX64MmuConfig *pg,
                      const SkrPe64Image *image,uint64_t at,void *out,size_t bytes) {
    if (!inside(at,bytes,STACK,STACK_SIZE) && !inside(at,bytes,ARENA,ARENA_BYTES) &&
        !inside(at,bytes,IMAGE,image->size)) return 0;
    const uint64_t last=at+bytes-1;
    for (uint64_t j=at;;j=(j|UINT64_C(4095))+1) {
        SkrX64MmuResult walk={0};
        if (skr_x64_mmu_probe(m,pg,j,SKR_X64_MMU_READ,0,&walk)!=SKR_X64_MMU_OK ||
            walk.physical_address!=j) return 0;
        if ((j|UINT64_C(4095))>=last) break;
    }
    const uint8_t *ram=NULL;
    if (skr_machine_ram_span(m,at,bytes,SKR_MACHINE_READ,&ram)!=SKR_MACHINE_OK) return 0;
    memcpy(out,ram,bytes);
    return 1;
}

static void trace_get_variable(const SkrMachine *m,const SkrX64MmuConfig *pg,
                               const SkrPe64Image *image,const uint64_t *v) {
    uint16_t name[RT_NAME_UNITS];
    uint8_t guid[16], word[2];
    unsigned n=0;
    int terminated=0;
    if (!(v[1]&1) && v[1]<=UINT64_MAX-2*RT_NAME_UNITS) {
        for (;n<RT_NAME_UNITS;++n) {
            if (!trace_read(m,pg,image,v[1]+2*n,word,2)) break;
            name[n]=(uint16_t)(word[0] | (uint16_t)word[1]<<8);
            if (!name[n]) { terminated=1; break; }
        }
    }
    fputs("runtime-get-variable name=",stdout);
    if (!terminated || !n) fputs("<invalid-or-too-long>",stdout);
    else for (unsigned i=0;i<n;++i) {
        const unsigned ch=name[i];
        if ((ch>='a' && ch<='z') || (ch>='A' && ch<='Z') ||
            (ch>='0' && ch<='9') || ch=='-' || ch=='_') putchar((int)ch);
        else printf("\\u%04x",ch);
    }
    fputs(" vendor-guid-le=",stdout);
    if (trace_read(m,pg,image,v[2],guid,sizeof guid)) {
        for (size_t i=0;i<sizeof guid;++i) printf("%02x",(unsigned)guid[i]);
    } else fputs("<invalid>",stdout);
    fputs(" status=not-serviced\n",stdout);
}
