/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Opt-in probe only. Immutable GPT media selected at process startup; the
 * guest gets read-only logical-partition access, never a host file handle. */
enum { VOLUME_HANDLE=DATA+0x718, VOLUME_RECORD=IMG_INTERFACE+0x100,
       VOLUME_MEDIA=VOLUME_RECORD+0x40, VOLUME_PATH=VOLUME_RECORD+0x80,
       VOLUME_TRAP=0x580, MAX_VOLUME_BYTES=128*1024*1024, MAX_READ_BYTES=64*1024 };
_Static_assert(HANDLE_TRAP+2<=VOLUME_TRAP && VOLUME_TRAP+14<=RT_TRAP,
               "volume overlaps probe thunks");

static const uint8_t block_guid[16]={
    0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
};
static const uint8_t path_guid[16]={
    0x91,0x6e,0x57,0x09,0x3f,0x6d,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
};

typedef struct ProbeVolume {
    uint8_t *image;
    SkrUefiBlockDisk partition;
    SkrUefiGptPartition geometry;
} ProbeVolume;

static int load_volume(const char *path,ProbeVolume *out) {
    const int fd=open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);
    if (fd<0) return 0;
    struct stat st;
    if (fstat(fd,&st)!=0 || !S_ISREG(st.st_mode) || st.st_size<=0 ||
        st.st_size>MAX_VOLUME_BYTES || st.st_size%SKR_UEFI_BLOCK_BYTES) {
        close(fd);
        return 0;
    }
    const size_t size=(size_t)st.st_size;
    FILE *f=fdopen(fd,"rb");
    if (!f) {close(fd);return 0;}
    ProbeVolume v={.image=malloc(size)};
    SkrUefiBlockDisk disk={0};
    const int ok=v.image && fread(v.image,1,size,f)==size && fgetc(f)==EOF && !ferror(f) &&
                 skr_uefi_block_init(&disk,v.image,size,0) &&
                 skr_uefi_gpt_open(&disk,1,1,&v.partition,&v.geometry);
    fclose(f);
    if (!ok) {free(v.image);return 0;}
    *out=v;
    return 1;
}

static int fill_volume(const ProbeVolume *v,uint8_t code[PAGE],uint8_t records[PAGE]) {
    const SkrUefiBlockEntrypoints entry={
        .reset=STUB+VOLUME_TRAP,.read=STUB+VOLUME_TRAP+4,
        .write=STUB+VOLUME_TRAP+8,.flush=STUB+VOLUME_TRAP+12
    };
    if (!skr_uefi_block_v1_records(&v->partition,VOLUME_MEDIA,&entry,
         records+VOLUME_RECORD-IMG_INTERFACE,records+VOLUME_MEDIA-IMG_INTERFACE) ||
        !skr_uefi_gpt_path(&v->geometry,NULL,0,records+VOLUME_PATH-IMG_INTERFACE,
                           PAGE-(VOLUME_PATH-IMG_INTERFACE))) return 0;
    for (unsigned j=0;j<4;++j) {
        const unsigned off=VOLUME_TRAP+4*j;
        code[off]=0xf4;code[off+1]=0xc3;
    }
    return 1;
}

static uint64_t volume_call(const ProbeVolume *vol,const SkrMachine *m,
                            const SkrX64MmuConfig *pg,unsigned slot,const uint64_t *v) {
    if (v[1]!=VOLUME_RECORD) return SKR_EFI_INVALID_PARAMETER;
    if (slot==2) return UINT64_C(0x8000000000000008); /* EFI_WRITE_PROTECTED */
    if (slot!=1) return UINT64_C(0x8000000000000003); /* EFI_UNSUPPORTED */
    const uint32_t media=(uint32_t)v[2];
    const uint64_t lba=v[8],size=v[9];
    const uint64_t sectors=vol->partition.size/SKR_UEFI_BLOCK_BYTES;
    if (media!=vol->partition.media_id) return SKR_EFI_MEDIA_CHANGED;
    if (size%SKR_UEFI_BLOCK_BYTES) return SKR_EFI_BAD_BUFFER_SIZE;
    if (size>MAX_READ_BYTES || lba>=sectors || size/SKR_UEFI_BLOCK_BYTES>sectors-lba)
        return SKR_EFI_INVALID_PARAMETER;
    if (!size) return SKR_EFI_SUCCESS;
    uint64_t dest;
    if (v[4]>UINT64_MAX-40 || !load64(m,pg,v[4]+40,&dest) ||
        !span(m,pg,dest,(size_t)size,1) || !touch(m,pg,dest,(size_t)size,1))
        return SKR_EFI_INVALID_PARAMETER;
    return skr_uefi_block_read(&vol->partition,m,media,lba,(size_t)size,dest);
}
