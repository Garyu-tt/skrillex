/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/exoboot_handoff.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
/* Exhaust the byte alphabet and the stem-length boundary independently. */
static void path_matrix(void)
{
    static const char prefix[] = "skrillex/machines/";
    static const char allowed[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz-_";
    const size_t start = sizeof prefix - 1;
    uint8_t slot[SKR_EXOBOOT_SLOT_SIZE];
    char out[SKR_EXOBOOT_PATH_CAP], before[sizeof out];
    memset(before, 0xa5, sizeof before);
    for (size_t stem = 0; stem <= 100; ++stem) {
        memset(slot, 0, sizeof slot);
        memcpy(slot, "SKRHAND1", 8);
        slot[8] = 1;
        slot[12] = (uint8_t)(start + stem + 4);
        memcpy(slot + 16, prefix, start);
        memset(slot + 16 + start, 'a', stem);
        memcpy(slot + 16 + start + stem, ".ini", 4);
        memcpy(out, before, sizeof out);
        const int valid = stem >= 1 && stem <= 60;
        assert(skr_exoboot_machine_path(slot, sizeof slot, out) == valid);
        if (valid) {
            assert(!memcmp(out, slot + 16, slot[12] + 1u));
        } else {
            assert(!memcmp(out, before, sizeof out));
        }
    }
    for (unsigned byte = 0; byte <= 255; ++byte) {
        memset(slot, 0, sizeof slot);
        memcpy(slot, "SKRHAND1", 8);
        slot[8] = 1;
        slot[12] = (uint8_t)(start + 5);
        memcpy(slot + 16, prefix, start);
        slot[16 + start] = (uint8_t)byte;
        memcpy(slot + 16 + start + 1, ".ini", 4);
        memcpy(out, before, sizeof out);
        const int valid = byte != 0 && byte <= 127 && strchr(allowed, (int)byte) != NULL;
        assert(skr_exoboot_machine_path(slot, sizeof slot, out) == valid);
        if (valid) {
            assert(!memcmp(out, slot + 16, slot[12] + 1u));
        } else {
            assert(!memcmp(out, before, sizeof out));
        }
    }
}
int main(void)
{
    path_matrix();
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
    puts("Exoboot V1 receiver: PASS");
    return 0;
}
