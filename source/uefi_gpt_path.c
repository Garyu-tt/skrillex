/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/uefi_gpt_path.h"
#include <string.h>

enum { SECTOR = SKR_UEFI_BLOCK_BYTES, GPT_HEADER_MIN=92, GPT_ENTRY_MIN=128,
       GPT_TABLE_MAX_BYTES=1024*1024 };

static uint64_t get(const uint8_t *p, unsigned n) {
    uint64_t v=0;
    for (unsigned j=0;j<n;++j) v|=(uint64_t)p[j]<<(8*j);
    return v;
}

static void put(uint8_t *p, unsigned n, uint64_t v) {
    for (unsigned j=0;j<n;++j,v>>=8) p[j]=(uint8_t)v;
}

static uint32_t crc32(const uint8_t *p,size_t n) {
    uint32_t s=UINT32_MAX;
    for (size_t j=0;j<n;++j) {
        s^=p[j];
        for (unsigned k=0;k<8;++k)
            s=(s>>1)^((s&1u)?UINT32_C(0xedb88320):0u);
    }
    return ~s;
}

static int nonzero(const uint8_t guid[16]) {
    uint8_t any=0;
    for (unsigned j=0;j<16;++j) any|=guid[j];
    return any!=0;
}

int skr_uefi_gpt_partition(const SkrUefiBlockDisk *disk, uint32_t number,
                           SkrUefiGptPartition *out) {
    if (!disk || !out || !number || disk->logical_partition || !disk->image || disk->size%SECTOR ||
        disk->size/SECTOR<6) return 0;
    const uint64_t sectors=disk->size/SECTOR;
    const uint8_t *h=disk->image+SECTOR;
    const uint64_t length=get(h+12,4), first=get(h+40,8), last=get(h+48,8);
    const uint64_t table_start=get(h+72,8), entries=get(h+80,4), stride=get(h+84,4);
    if (memcmp(h,"EFI PART",8) || get(h+8,4)!=0x10000 || get(h+20,4) ||
        length<GPT_HEADER_MIN || length>SECTOR || get(h+24,8)!=1 ||
        get(h+32,8)!=sectors-1 || !nonzero(h+56) ||
        first>=sectors || last<first || last>=sectors-1 ||
        stride<GPT_ENTRY_MIN || stride%GPT_ENTRY_MIN ||
        (stride&(stride-1)) || !entries || number>entries ||
        entries>GPT_TABLE_MAX_BYTES/stride) return 0;
    const uint64_t bytes=entries*stride, blocks=(bytes+SECTOR-1)/SECTOR;
    if (table_start<2 || table_start>=first || blocks>first-table_start ||
        blocks>sectors-2-last) return 0;
    uint8_t header[SECTOR];
    memcpy(header,h,(size_t)length);
    memset(header+16,0,4);
    if (crc32(header,(size_t)length)!=get(h+16,4)) return 0;
    const uint8_t *table=disk->image+(size_t)table_start*SECTOR;
    if (crc32(table,(size_t)bytes)!=get(h+88,4)) return 0;
    const uint8_t *e=table+(size_t)(number-1)*stride;
    const uint64_t start=get(e+32,8), end=get(e+40,8);
    if (!nonzero(e) || !nonzero(e+16) || start<first || end<start || end>last) return 0;
    SkrUefiGptPartition p={.number=number,.first_lba=start,.blocks=end-start+1};
    memcpy(p.type_guid,e,16);
    memcpy(p.unique_guid,e+16,16);
    *out=p;
    return 1;
}

int skr_uefi_gpt_open(const SkrUefiBlockDisk *disk, uint32_t entry_number,
                      uint32_t media_id, SkrUefiBlockDisk *view,
                      SkrUefiGptPartition *partition) {
    SkrUefiGptPartition p;
    SkrUefiBlockDisk v;
    if (!view || !partition || !skr_uefi_gpt_partition(disk,entry_number,&p) ||
        !skr_uefi_block_init(&v,disk->image+(size_t)p.first_lba*SECTOR,
                            (size_t)p.blocks*SECTOR,media_id)) return 0;
    v.logical_partition=1;
    *view=v;
    *partition=p;
    return 1;
}

static int canonical_path(const uint16_t *p,size_t n) {
    if (!p) return n==0;
    if (n<2 || n>SKR_UEFI_GPT_PATH_MAX_CHARS || p[0]!='\\') return 0;
    size_t start=1;
    for (size_t j=1;j<=n;++j) {
        if (j==n || p[j]=='\\') {
            const size_t count=j-start;
            if (!count || p[j-1]==' ' || p[j-1]=='.') return 0;
            start=j+1;
        } else {
            const uint16_t c=p[j];
            if (c<32 || (c>=0xd800 && c<=0xdfff) || c>=0xfffe ||
                c=='/' || c==':' || c=='?' || c=='*' || c=='"' ||
                c=='<' || c=='>' || c=='|') return 0;
        }
    }
    return 1;
}

size_t skr_uefi_gpt_path(const SkrUefiGptPartition *p,
                        const uint16_t *file, size_t chars,
                        uint8_t *out, size_t capacity) {
    if (!p || !out || !p->number || !p->first_lba || !p->blocks ||
        p->blocks-1>UINT64_MAX-p->first_lba || !nonzero(p->unique_guid) ||
        !canonical_path(file,chars)) return 0;
    uint8_t bytes[SKR_UEFI_GPT_PATH_MAX_BYTES]={0};
    size_t pos=SKR_UEFI_GPT_HD_BYTES;
    const size_t file_bytes=chars ? 4+2*(chars+1) : 0;
    if (capacity<pos+file_bytes+4) return 0;
    bytes[0]=4; bytes[1]=1; put(bytes+2,2,pos);
    put(bytes+4,4,p->number);
    put(bytes+8,8,p->first_lba);
    put(bytes+16,8,p->blocks);
    memcpy(bytes+24,p->unique_guid,16);
    bytes[40]=2; bytes[41]=2; /* GPT partition format and GUID signature. */
    if (chars) {
        bytes[pos]=4; bytes[pos+1]=4;
        put(bytes+pos+2,2,file_bytes);
        for (size_t j=0;j<chars;++j) put(bytes+pos+4+2*j,2,file[j]);
        pos+=file_bytes;
    }
    bytes[pos]=0x7f; bytes[pos+1]=0xff; bytes[pos+2]=4;
    pos+=4;
    memcpy(out,bytes,pos);
    return pos;
}
