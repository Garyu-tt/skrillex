/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Linux host-only memory-boundary regression; not a firmware test. */
#define _GNU_SOURCE
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static unsigned char *guarded(size_t page) {
    unsigned char *p = mmap(NULL, page*3, PROT_NONE,
                            MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
    assert(p != MAP_FAILED);
    assert(mprotect(p+page, page, PROT_READ|PROT_WRITE)==0);
    return p;
}
int main(void) {
    long sys = sysconf(_SC_PAGESIZE);
    assert(sys >= SKR_EXOBOOT_SLOT_SIZE);
    size_t page = (size_t)sys;
    unsigned char *a = guarded(page), *b = guarded(page);
    unsigned char valid[SKR_EXOBOOT_SLOT_SIZE] = "SKRHAND1";
    const char name[] = "skrillex/machines/arch-01.ini";
    valid[8]=1; valid[12]=(uint8_t)(sizeof name-1);
    memcpy(valid+16,name,sizeof name);
    char *out = (char *)(b+2*page-SKR_EXOBOOT_PATH_CAP);
    unsigned char before[SKR_EXOBOOT_PATH_CAP];
    memset(before,0xa5,sizeof before);
    memset(b+page,0xa5,page);
    for (size_t n=0;n<sizeof valid;++n) {
        unsigned char *slot=a+2*page-n;
        if(n) memcpy(slot,valid,n);
        assert(!skr_exoboot_machine_path(slot,n,out));
        assert(!memcmp(out,before,sizeof before));
    }
    for (unsigned edge=0;edge<2;++edge) {
        unsigned char *slot=edge ? a+2*page-sizeof valid : a+page;
        memcpy(slot,valid,sizeof valid);
        assert(mprotect(a+page,page,PROT_READ)==0);
        assert(skr_exoboot_machine_path(slot,sizeof valid,out));
        assert(!strcmp(out,name));
        for(size_t i=sizeof name;i<sizeof before;++i) assert((unsigned char)out[i]==0xa5);
        for(size_t i=0;i<page-sizeof before;++i) assert(b[page+i]==0xa5);
        assert(mprotect(a+page,page,PROT_READ|PROT_WRITE)==0);
        memset(out,0xa5,sizeof before);
    }
    assert(munmap(a,page*3)==0 && munmap(b,page*3)==0);
    puts("Exoboot V1 guard pages: 146 cases PASS");
    return 0;
}
