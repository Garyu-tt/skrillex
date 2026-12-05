/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/exoboot_payload_span.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t payload[0x30000u + 16u];
static char output[SKR_EXOBOOT_PATH_CAP];
static unsigned cases;
static const char name[]="skrillex/machines/arch-01.ini";

static void prepare(size_t offset)
{
    memset(payload,0,sizeof payload);
    memcpy(payload+offset,"SKRHAND1",8);
    payload[offset+8]=1;
    payload[offset+12]=(uint8_t)(sizeof name-1);
    memcpy(payload+offset+16,name,sizeof name-1);
}
static void reject(const uint8_t *p,size_t n,size_t offset)
{
    char saved[sizeof output];
    memset(output,0xa5,sizeof output);
    memcpy(saved,output,sizeof output);
    assert(!skr_exoboot_payload_machine_path(p,n,offset,output));
    assert(!memcmp(output,saved,sizeof output));
    ++cases;
}
int main(void)
{
    /* Every possible legal aligned slot location, including the maximum. */
    for(size_t offset=16;offset<=0x30000u-SKR_EXOBOOT_SLOT_SIZE;offset+=16){
        /* The suffix from the previous case is not trusted or scanned. */
        memset(payload+offset,0,SKR_EXOBOOT_SLOT_SIZE);
        memcpy(payload+offset,"SKRHAND1",8);
        payload[offset+8]=1;
        payload[offset+12]=(uint8_t)(sizeof name-1);
        memcpy(payload+offset+16,name,sizeof name-1);
        const size_t n=offset+SKR_EXOBOOT_SLOT_SIZE;
        assert(skr_exoboot_payload_machine_path(payload,n,offset,output));
        assert(!strcmp(output,name)); ++cases;
        reject(payload,n,offset-1);
        reject(payload,n,offset+1);
        reject(payload,n-1,offset);
        reject(payload,n+1,offset);
        reject(payload,n,0);
        reject(payload,n,SIZE_MAX);
    }
    prepare(0); reject(payload,SKR_EXOBOOT_SLOT_SIZE,0);
    prepare(17); reject(payload,17+SKR_EXOBOOT_SLOT_SIZE,17);
    prepare(0x30000u-SKR_EXOBOOT_SLOT_SIZE+16);
    reject(payload,sizeof payload,sizeof payload-SKR_EXOBOOT_SLOT_SIZE);
    reject(payload,SIZE_MAX,SIZE_MAX-SKR_EXOBOOT_SLOT_SIZE);
    reject(NULL,160,16);
    for(size_t n=0;n<SKR_EXOBOOT_SLOT_SIZE;++n) reject(payload,n,16);
    prepare(16); payload[16+8]=2; reject(payload,160,16);
    prepare(16); payload[16+143]=1; reject(payload,160,16);
    prepare(16); assert(!skr_exoboot_payload_machine_path(payload,160,16,NULL)); ++cases;
    printf("Exoboot bounded payload span: %u cases PASS\n",cases);
    return 0;
}
