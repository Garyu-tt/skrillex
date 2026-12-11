/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* V1 path grammar: 1..60 ASCII identifier bytes, exact prefix and suffix.
 * Failure must leave the entire output unchanged, and success is reusable. */
static void path_boundaries(void)
{
    const char root[] = "skrillex/machines/";
    const size_t prefix = sizeof root - 1;
    const char allowed[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE];
    char out[SKR_EXOBOOT_PATH_CAP], original[sizeof out];
    memset(original,0x5a,sizeof original);
    for (unsigned n=0;n<=255;++n) {
        memset(slot,0,sizeof slot);
        memcpy(slot,"SKRHAND1",8); slot[8]=1; slot[12]=(uint8_t)n;
        memcpy(slot+16,root,prefix);
        if (n>=prefix+4 && n<SKR_EXOBOOT_PATH_CAP) {
            memset(slot+16+prefix,'A',n-prefix-4);
            memcpy(slot+16+n-4,".ini",4);
        }
        memcpy(out,original,sizeof out);
        int valid=n>prefix+4 && n<=prefix+64;
        assert(!!skr_exoboot_machine_path(slot,sizeof slot,out)==valid);
        if (valid) { assert(!memcmp(out,slot+16,n)); assert(out[n]==0); }
        else assert(!memcmp(out,original,sizeof out));
    }
    const char name[]="skrillex/machines/AAA.ini";
    memset(slot,0,sizeof slot);
    memcpy(slot,"SKRHAND1",8); slot[8]=1; slot[12]=sizeof name-1;
    memcpy(slot+16,name,sizeof name);
    for (size_t pos=0;pos<3;++pos) for (unsigned byte=0;byte<=255;++byte) {
        slot[16+prefix+pos]=(uint8_t)byte;
        memcpy(out,original,sizeof out);
        int valid=byte!=0 && memchr(allowed,(int)byte,sizeof allowed-1)!=NULL;
        assert(!!skr_exoboot_machine_path(slot,sizeof slot,out)==valid);
        if (valid) assert(!memcmp(out,slot+16,sizeof name));
        else assert(!memcmp(out,original,sizeof out));
        slot[16+prefix+pos]='A';
        assert(skr_exoboot_machine_path(slot,sizeof slot,out));
        assert(!strcmp(out,name));
    }
    memcpy(out,original,sizeof out);
    assert(!skr_exoboot_machine_path(NULL,sizeof slot,out));
    assert(!memcmp(out,original,sizeof out));
    assert(!skr_exoboot_machine_path(slot,sizeof slot,NULL));
    assert(!skr_exoboot_machine_path(slot,sizeof slot+1,out));
    assert(!memcmp(out,original,sizeof out));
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
