/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Standalone: cc -std=c11 -Iinclude tests/efi_map_atomicity_regression.c
 * source/efi_pages.c source/machine.c -o /tmp/efi-map-test && /tmp/efi-map-test */
#include "skrillex/efi_pages.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint64_t read_value(const SkrMachine *m, uint64_t a, unsigned width) {
    uint64_t value;
    assert(skr_machine_read_le(m, a, width, &value) == SKR_MACHINE_OK);
    return value;
}

int main(void) {
    const uint64_t base=0x40000, out=0x80000, ro=0x90000;
    SkrMachine machine={0};
    SkrEfiPages pages={0};
    uint8_t ram[3*SKR_EFI_PAGE_BYTES]={0}, outputs[256], readonly[128];
    memset(outputs,0xa5,sizeof outputs); memset(readonly,0x5a,sizeof readonly);
    assert(skr_machine_map_ram(&machine,out,outputs,sizeof outputs,SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&machine,ro,readonly,sizeof readonly,SKR_MACHINE_READ)==SKR_MACHINE_OK);
    assert(skr_efi_pages_map(&pages,&machine,base,ram,3)==SKR_MACHINE_OK);
    assert(skr_efi_allocate_pages(&pages,0,2,1,out+240)==0);
    uint8_t allocation[sizeof pages.allocated]; memcpy(allocation,pages.allocated,sizeof allocation);
    const uint64_t key=pages.key;
    const uint64_t good[]={out,out+64,out+8,out+16,out+24};
    uint8_t before[sizeof outputs];
    /* Required capacity is 80 bytes: one allocated page, two free pages. */
    for(unsigned capacity=0;capacity<80;capacity++) {
        assert(skr_machine_write_le(&machine,out,8,capacity)==SKR_MACHINE_OK);
        memcpy(before,outputs,sizeof before);
        assert(skr_efi_get_memory_map(&pages,out,0,0,0,0)==UINT64_C(0x8000000000000005));
        assert(read_value(&machine,out,8)==80);
        assert(!memcmp(before+8,outputs+8,sizeof outputs-8));
        assert(pages.key==key&&!memcmp(allocation,pages.allocated,sizeof allocation));
    }
    for(unsigned field=0;field<5;field++) {
        const unsigned width=field==1?80:field==4?4:8;
        const uint64_t bad[]={0,ro,out+sizeof outputs-width+1,UINT64_MAX};
        for(unsigned i=0;i<sizeof bad/sizeof bad[0];i++) {
            uint64_t args[5]; memcpy(args,good,sizeof args); args[field]=bad[i];
            assert(skr_machine_write_le(&machine,out,8,80)==SKR_MACHINE_OK);
            memcpy(before,outputs,sizeof before);
            assert(skr_efi_get_memory_map(&pages,args[0],args[1],args[2],args[3],args[4])==UINT64_C(0x8000000000000002));
            assert(!memcmp(before,outputs,sizeof outputs));
            for(unsigned j=0;j<sizeof readonly;j++) assert(readonly[j]==0x5a);
            assert(pages.key==key&&!memcmp(allocation,pages.allocated,sizeof allocation));
        }
    }
    memcpy(before,outputs,sizeof before);
    assert(skr_efi_get_memory_map(&pages,good[0],good[1],good[2],good[3],good[4])==0);
    assert(read_value(&machine,out,8)==80&&read_value(&machine,out+8,8)==key);
    assert(read_value(&machine,out+16,8)==40&&read_value(&machine,out+24,4)==1);
    assert(read_value(&machine,out+64,4)==2&&read_value(&machine,out+72,8)==base&&read_value(&machine,out+88,8)==1);
    assert(read_value(&machine,out+104,4)==7&&read_value(&machine,out+112,8)==base+SKR_EFI_PAGE_BYTES&&read_value(&machine,out+128,8)==2);
    assert(!memcmp(before+28,outputs+28,36)&&!memcmp(before+144,outputs+144,sizeof outputs-144));
    assert(pages.key==key&&!memcmp(allocation,pages.allocated,sizeof allocation));
    puts("EFI map atomicity: 101 cases passed");
    return 0;
}
