/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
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
    /* The byte ABI allows exactly ASCII alphanumerics, '-' and '_' in the stem.
     * Test both ends of the stem, including embedded NUL and non-ASCII bytes. */
    const char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
    const char root[] = "skrillex/machines/";
    const size_t prefix = sizeof root - 1;
    for (size_t pos = 0; pos < 3; pos += 2) {
        for (unsigned byte = 0; byte < 256; ++byte) {
            memset(slot+16,0,SKR_EXOBOOT_PATH_CAP);
            memcpy(slot+16,root,prefix);
            memcpy(slot+16+prefix,"aaa.ini",7);
            slot[12]=(uint8_t)(prefix+7);
            slot[16+prefix+pos]=(uint8_t)byte;
            memset(out,0xa5,sizeof out);
            memcpy(original,out,sizeof out);
            int allowed = byte != 0 && memchr(alphabet,(int)byte,sizeof alphabet-1)!=NULL;
            assert(skr_exoboot_machine_path(slot,sizeof slot,out)==allowed);
            if (allowed) {
                assert(!memcmp(out,slot+16,slot[12]+1));
            } else {
                assert(!memcmp(out,original,sizeof out));
            }
        }
    }
    /* The documented length budget includes the four-byte .ini suffix. */
    for (size_t stem=0;stem<=100;++stem) {
        memset(slot+16,0,SKR_EXOBOOT_PATH_CAP);
        memcpy(slot+16,root,prefix);
        memset(slot+16+prefix,'a',stem);
        memcpy(slot+16+prefix+stem,".ini",4);
        slot[12]=(uint8_t)(prefix+stem+4);
        memset(out,0xa5,sizeof out);
        memcpy(original,out,sizeof out);
        int allowed=stem>=1 && stem<=60;
        assert(skr_exoboot_machine_path(slot,sizeof slot,out)==allowed);
        if (allowed) {
            assert(!memcmp(out,slot+16,slot[12]+1));
        } else {
            assert(!memcmp(out,original,sizeof out));
        }
    }
    puts("Exoboot V1 receiver: PASS");
    return 0;
}
