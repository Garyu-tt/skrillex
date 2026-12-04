/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_gpt_path.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { B=512, SECTORS=64, START=8, LAST=55, PART=9, PART_BLOCKS=4 };
static uint8_t disk_bytes[B*SECTORS];
static const uint8_t esp_type[16]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0,0xa0,0xc9,0x3e,0xc9,0x3b};
static const uint8_t guid[16]={0xde,0xad,0x12,0x43,0x32,0xc2,0x46,0x00,0x88,0x99,0x00,0xab,0xcd,0xef,0x77,0x66};
static void put(uint8_t *p,unsigned n,uint64_t value) {
    for (unsigned j=0;j<n;++j,value>>=8) p[j]=(uint8_t)value;
}
static uint64_t get(const uint8_t *p,unsigned n) {
    uint64_t value=0;
    for (unsigned j=0;j<n;++j) value|=(uint64_t)p[j]<<(8*j);
    return value;
}
/* Bit-by-bit division oracle for the CRC field. */
static uint32_t crc(const uint8_t *p,size_t n) {
    uint32_t rem=~UINT32_C(0);
    for(size_t j=0;j<n;++j) for(unsigned bit=0;bit<8;++bit) {
        const uint32_t carry=(rem^(p[j]>>bit))&1u;
        rem>>=1;
        if(carry) rem^=UINT32_C(0xedb88320);
    }
    return ~rem;
}
static void seal(void) {
    put(disk_bytes+B+88,4,crc(disk_bytes+2*B,B));
    put(disk_bytes+B+16,4,0);
    put(disk_bytes+B+16,4,crc(disk_bytes+B,92));
}
static void fixture(void) {
    memset(disk_bytes,0,sizeof disk_bytes);
    uint8_t *h=disk_bytes+B, *p=disk_bytes+2*B+128;
    memcpy(h,"EFI PART",8); put(h+8,4,0x10000); put(h+12,4,92);
    put(h+24,8,1); put(h+32,8,SECTORS-1);
    put(h+40,8,START); put(h+48,8,LAST);
    memcpy(h+56,guid,16); h[56]^=1;
    put(h+72,8,2); put(h+80,4,4); put(h+84,4,128);
    memcpy(p,esp_type,16); memcpy(p+16,guid,16);
    put(p+32,8,PART); put(p+40,8,PART+PART_BLOCKS-1);
    put(disk_bytes+PART*B,4,0x15000ceb); /* Opaque first partition sector. */
    seal();
}
int main(void) {
    fixture();
    SkrUefiBlockDisk disk={0},view={0};
    SkrUefiGptPartition p={0};
    assert(skr_uefi_block_init(&disk,disk_bytes,sizeof disk_bytes,1));
    assert(!skr_uefi_gpt_open(&disk,1,2,&view,&p));
    assert(!skr_uefi_gpt_open(&disk,5,2,&view,&p));
    assert(!view.image && !p.number);
    ++disk_bytes[B+56];
    assert(!skr_uefi_gpt_open(&disk,2,2,&view,&p));
    fixture();
    ++disk_bytes[2*B+128];
    assert(!skr_uefi_gpt_open(&disk,2,2,&view,&p));
    fixture();
    put(disk_bytes+2*B+128+40,8,LAST+1); seal();
    assert(!skr_uefi_gpt_open(&disk,2,2,&view,&p));
    fixture();
    put(disk_bytes+B+84,4,0); seal();
    assert(!skr_uefi_gpt_open(&disk,2,2,&view,&p));
    fixture();
    assert(skr_uefi_gpt_open(&disk,2,2,&view,&p));
    assert(!skr_uefi_gpt_partition(&view,2,&p));
    assert(p.number==2 && p.first_lba==PART && p.blocks==PART_BLOCKS);
    assert(!memcmp(p.unique_guid,guid,16) && !memcmp(p.type_guid,esp_type,16));
    assert(view.image==disk_bytes+PART*B && view.size==PART_BLOCKS*B);
    uint8_t buf[B]={0}, protocol[48], media[32];
    SkrMachine m={0};
    const SkrUefiBlockEntrypoints entry={.reset=0x1100,.read=0x1200,.write=0x1300,.flush=0x1400};
    assert(skr_uefi_block_v1_records(&view,0x3000,&entry,protocol,media));
    assert(media[6]==1 && media[7]==1 && get(media+24,8)==PART_BLOCKS-1);
    assert(skr_machine_map_ram(&m,0x2000,buf,sizeof buf,SKR_MACHINE_READ|SKR_MACHINE_WRITE)==SKR_MACHINE_OK);
    assert(skr_uefi_block_read(&view,&m,2,PART_BLOCKS,B,0x2000)==SKR_EFI_INVALID_PARAMETER);
    assert(skr_uefi_block_read(&view,&m,2,0,B,0x2000)==SKR_EFI_SUCCESS);
    assert(get(buf,4)==0x15000ceb && !memcmp(buf,disk_bytes+PART*B,B));

    uint8_t path[SKR_UEFI_GPT_PATH_MAX_BYTES];
    memset(path,0xa5,sizeof path);
    const uint16_t file[]={'\\','E','F','I','\\','B','O','O','T','X','6','4','.','E','F','I'};
    const uint16_t invalid[]={'\\','.','.','\\','X'};
    const uint16_t unpaired[]={'\\',0xd900};
    const size_t chars=sizeof file/sizeof *file;
    assert(!skr_uefi_gpt_path(&p,file,chars,path,45));
    assert(!skr_uefi_gpt_path(&p,invalid,5,path,sizeof path));
    assert(!skr_uefi_gpt_path(&p,unpaired,2,path,sizeof path));
    assert(!skr_uefi_gpt_path(&p,file,261,path,sizeof path));
    for (size_t j=0;j<sizeof path;++j) assert(path[j]==0xa5);
    assert(skr_uefi_gpt_path(&p,NULL,0,path,sizeof path)==46);
    assert(get(path+42,4)==0x0004ff7f);
    const size_t found=skr_uefi_gpt_path(&p,file,chars,path,sizeof path);
    assert(found==42+4+2*(chars+1)+4);
    assert(get(path,4)==0x002a0104 && get(path+4,4)==2 && get(path+8,8)==PART);
    assert(get(path+16,8)==PART_BLOCKS && !memcmp(path+24,guid,16) && get(path+40,2)==0x0202);
    assert(get(path+42,2)==0x0404 && get(path+44,2)==4+2*(chars+1));
    for(size_t j=0;j<chars;++j) assert(get(path+46+2*j,2)==file[j]);
    assert(get(path+found-6,2)==0 && get(path+found-4,4)==0x0004ff7f);
    assert(path[found]==0xa5);
    puts("CRC-checked GPT partition, relative read-only Block I/O and EFI media device paths: PASS");
}
