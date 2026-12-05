/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* V1 wire boundaries: independent explicit ASCII alphabet and lengths. */
static void path_boundaries(void)
{
    const char prefix[]="skrillex/machines/";
    const size_t p=sizeof prefix-1;
    const char alphabet[]="0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE], before[sizeof slot];
    char guarded[SKR_EXOBOOT_PATH_CAP+2], original[sizeof guarded];
    for (size_t len=0;len<=61;++len) {
        memset(slot,0,sizeof slot); memcpy(slot,"SKRHAND1",8); slot[8]=1;
        slot[12]=(uint8_t)(p+len+4);
        memcpy(slot+16,prefix,p); memset(slot+16+p,'A',len);
        memcpy(slot+16+p+len,".ini",4);
        memcpy(before,slot,sizeof slot); memset(guarded,0x5a,sizeof guarded);
        memcpy(original,guarded,sizeof guarded);
        int ok=skr_exoboot_machine_path(slot,sizeof slot,guarded+1);
        assert(ok==(len>=1 && len<=60));
        assert(!memcmp(slot,before,sizeof slot));
        if (ok) {
            assert(!memcmp(guarded+1,slot+16,p+len+5));
            assert(guarded[0]==0x5a && guarded[sizeof guarded-1]==0x5a);
        } else assert(!memcmp(guarded,original,sizeof guarded));
    }
    for (unsigned c=0;c<256;++c) {
        memset(slot,0,sizeof slot); memcpy(slot,"SKRHAND1",8); slot[8]=1;
        slot[12]=(uint8_t)(p+5); memcpy(slot+16,prefix,p);
        slot[16+p]=(uint8_t)c; memcpy(slot+17+p,".ini",4);
        memcpy(before,slot,sizeof slot); memset(guarded,0x5a,sizeof guarded);
        memcpy(original,guarded,sizeof guarded);
        int expected=memchr(alphabet,(int)c,sizeof alphabet-1)!=NULL;
        int ok=skr_exoboot_machine_path(slot,sizeof slot,guarded+1);
        assert(ok==expected && !memcmp(slot,before,sizeof slot));
        if (ok) {
            assert(!memcmp(guarded+1,slot+16,p+6));
            assert(guarded[0]==0x5a && guarded[sizeof guarded-1]==0x5a);
        } else assert(!memcmp(guarded,original,sizeof guarded));
    }
}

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
    path_boundaries();
    puts("Exoboot V1 receiver: PASS");
    return 0;
}
