/* SPDX-License-Identifier: GPL-3.0-or-later */
/* QEMU 8.2 plugin API v1; single-vCPU diagnostic, not a retirement oracle. */
#include <qemu-plugin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;
enum { BUCKETS = 65536, MAX_RECORDS = 500000 };
typedef struct Record {
    struct Record *next;
    uint64_t pc, hits, first;
    size_t size;
    unsigned char bytes[15];
} Record;
static Record *table[BUCKETS];
static uint64_t total, entries;
static bool frozen, overflow, reached;
static FILE *output;
static void dump(void) {
    if (!output) return;
    fprintf(output, "# dispatched_before_init=%" PRIu64 "\n# init_entry_seen=%u\n# overflow=%u\n",
            total, (unsigned)reached, (unsigned)overflow);
    fputs("first_dispatch\thits\tpc\tbytes\n", output);
    for (unsigned i = 0; i < BUCKETS; ++i)
        for (Record *r = table[i]; r; r = r->next) {
            if (!r->hits) continue;
            fprintf(output, "%" PRIu64 "\t%" PRIu64 "\t%016" PRIx64 "\t",r->first,r->hits,r->pc);
            for (size_t b = 0; b < r->size; ++b) fprintf(output,"%02x",(unsigned)r->bytes[b]);
            fputc('\n',output);
        }
    if (fclose(output)) abort();
    output = NULL;
}
static void execute(unsigned cpu, void *data) {
    if (cpu != 0) abort();
    if (frozen) return;
    Record *r = data;
    /* The pinned synthetic init ELF enters at 0x400100; require independent
       serial marker before treating this as a completed boot. */
    if (r && r->pc == UINT64_C(0x400100)) {
        reached = true;
        frozen = true;
        dump();
        return;
    }
    ++total;
    if (r) {
        if (!r->hits) r->first = total;
        ++r->hits;
    }
}
static void translate(qemu_plugin_id_t id, struct qemu_plugin_tb *tb) {
    (void)id;
    if (frozen) return;
    for (size_t i=0;i<qemu_plugin_tb_n_insns(tb);++i) {
        struct qemu_plugin_insn *insn=qemu_plugin_tb_get_insn(tb,i);
        uint64_t pc=qemu_plugin_insn_vaddr(insn);
        size_t n=qemu_plugin_insn_size(insn);
        const void *bytes=qemu_plugin_insn_data(insn);
        Record *r=NULL;
        if (n && n<=15 && bytes) {
            unsigned h=(unsigned)(pc ^ (pc>>32)) & (BUCKETS-1);
            for (r=table[h]; r; r=r->next)
                if (r->pc==pc && r->size==n && !memcmp(r->bytes,bytes,n)) break;
            if (!r && entries<MAX_RECORDS) {
                r=calloc(1,sizeof *r);
                if (!r) abort();
                r->pc=pc; r->size=n; memcpy(r->bytes,bytes,n);
                r->next=table[h]; table[h]=r; ++entries;
            }
        }
        if (!r) overflow=true;
        qemu_plugin_register_vcpu_insn_exec_cb(insn,execute,QEMU_PLUGIN_CB_NO_REGS,r);
    }
}
static void finish(qemu_plugin_id_t id, void *data) {
    (void)id; (void)data;
    dump();
    for (unsigned i=0;i<BUCKETS;++i) {
        Record *r=table[i];
        while (r) { Record *next=r->next; free(r); r=next; }
    }
}
QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id,const qemu_info_t *info,int argc,char **argv) {
    if (!info->system_emulation || strcmp(info->target_name,"x86_64") ||
        argc!=1 || strncmp(argv[0],"out=",4)) return -1;
    output=fopen(argv[0]+4,"w");
    if (!output) return -1;
    qemu_plugin_register_vcpu_tb_trans_cb(id,translate);
    qemu_plugin_register_atexit_cb(id,finish,NULL);
    return 0;
}
