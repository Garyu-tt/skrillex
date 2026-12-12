/* SPDX-License-Identifier: GPL-2.0-or-later */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#if defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
/* Guard both ends independently. The parser must read a genuinely read-only
 * wire slot and must not touch destination bytes on a late validation failure. */
static void page_guard_matrix(void)
{
    long page = sysconf(_SC_PAGESIZE);
    assert(page >= SKR_EXOBOOT_SLOT_SIZE && page >= SKR_EXOBOOT_PATH_CAP);
    size_t p = (size_t)page;
    uint8_t *in = mmap(NULL,3*p,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    uint8_t *out = mmap(NULL,3*p,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(in != MAP_FAILED && out != MAP_FAILED);
    assert(mprotect(out+p,p,PROT_READ|PROT_WRITE)==0);
    for (unsigned a=0;a<2;++a) for (unsigned b=0;b<2;++b) {
        uint8_t *slot=in+p+(a?p-SKR_EXOBOOT_SLOT_SIZE:0);
        char *dest=(char *)(out+p+(b?p-SKR_EXOBOOT_PATH_CAP:0));
        for (unsigned len=1;len<=60;++len) {
            char name[SKR_EXOBOOT_PATH_CAP]="skrillex/machines/";
            size_t prefix=strlen(name);
            memset(name+prefix,'a',len);
            memcpy(name+prefix+len,".ini",5);
            size_t n=strlen(name);
            assert(mprotect(in+p,p,PROT_READ|PROT_WRITE)==0);
            memset(slot,0,SKR_EXOBOOT_SLOT_SIZE);
            memcpy(slot,"SKRHAND1",8); slot[8]=1; slot[12]=(uint8_t)n;
            memcpy(slot+16,name,n);
            assert(mprotect(in+p,p,PROT_READ)==0);
            memset(dest,0xa5,SKR_EXOBOOT_PATH_CAP);
            assert(skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,dest));
            assert(!memcmp(dest,name,n+1));
            char saved[SKR_EXOBOOT_PATH_CAP]; memcpy(saved,dest,sizeof saved);
            assert(mprotect(in+p,p,PROT_READ|PROT_WRITE)==0);
            slot[SKR_EXOBOOT_SLOT_SIZE-1]=1;
            assert(mprotect(in+p,p,PROT_READ)==0);
            assert(!skr_exoboot_machine_path(slot,SKR_EXOBOOT_SLOT_SIZE,dest));
            assert(!memcmp(dest,saved,sizeof saved));
        }
    }
    assert(munmap(in,3*p)==0); assert(munmap(out,3*p)==0);
}
#endif
int main(void)
{
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE] = "SKRHAND1";
    slot[8]=1;
    char out[SKR_EXOBOOT_PATH_CAP];
    memset(out,0xa5,sizeof out);
    char original[sizeof out];
    memcpy(original,out,sizeof out);
    assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
    assert(!memcmp(out,original,sizeof out));
    const char *name="skrillex/machines/arch-01.ini";
    slot[12]=(uint8_t)strlen(name);
    memcpy(slot+16,name,strlen(name));
    assert(skr_exoboot_machine_path(slot,sizeof slot,out));
    assert(!strcmp(out,name));
    memcpy(original,out,sizeof out);
    for(size_t n=0;n<sizeof slot;++n) {
        assert(!skr_exoboot_machine_path(slot,n,out));
        assert(!memcmp(out,original,sizeof out));
    }
    /* Every header byte and every trailing reserved byte must be checked. */
    for(size_t i=0;i<16;++i) {
        uint8_t saved=slot[i];
        slot[i]=0xff;
        assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
        assert(!memcmp(out,original,sizeof out));
        slot[i]=saved;
    }
    for(size_t i=16+strlen(name);i<sizeof slot;++i) {
        slot[i]=1;
        assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
        assert(!memcmp(out,original,sizeof out));
        slot[i]=0;
    }
    const char *bad[]={"skrillex/machines/../arch.ini","skrillex/machines/.ini",
                       "skrillex/machines/a/b.ini","skrillex/machines/a.iso","/arch.ini"};
    for(size_t i=0;i<sizeof bad/sizeof bad[0];++i) {
        memset(slot+16,0,128);
        slot[12]=(uint8_t)strlen(bad[i]);
        memcpy(slot+16,bad[i],slot[12]);
        assert(!skr_exoboot_machine_path(slot,sizeof slot,out));
        assert(!memcmp(out,original,sizeof out));
    }
#if defined(__linux__)
    page_guard_matrix();
#endif
    puts("Exoboot V1 receiver: PASS");
    return 0;
}
