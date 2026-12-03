/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/efi_pages.h"
#include "skrillex/pe64_image.h"
#include "skrillex/x64_run.h"

#include "fat12_fixture.h"
#ifdef SKR_TEST_FRAGMENT_VOLUME
#include "fat12_fragment.h"
#elif defined(SKR_TEST_SUBDIR_VOLUME)
#include "fat12_subdir.h"
#endif
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Opt-in host EFI profile with one leaf page table. Guest addresses are identity mapped.
 * Seven fixed pages plus the explicitly budgeted arena outside the PE image. */
enum { PAGE = 4096, PT = 0x1000, TABLE = 0x5000, THUNK = 0x6000,
       STACK = 0x7000, ARENA = 0x8000, UPPER_ARENA = 0x100000, MAPPING_END = 512 * PAGE, IMAGE_HANDLE = 0x10000, LOADED_IMAGE = TABLE + 512, END = THUNK + 8 };

/* The entire relocation window is disjoint from the low RAM and LAPIC. */
_Static_assert(SKR_PE64_EFI_RELOCATION_BASE >= ARENA + PAGE &&
               SKR_PE64_EFI_RELOCATION_BASE + SKR_PE64_MAX_IMAGE_BYTES <= SKR_X64_LAPIC_BASE,
               "EFI relocation window overlaps reserved guest addresses");

static void put(uint8_t *p, unsigned n, uint64_t v) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (8*i));
}

static void header(uint8_t *p, uint64_t signature, unsigned size) {
    put(p,8,signature);
    put(p+8,4,0x20064);
    put(p+12,4,size);
    uint32_t crc = UINT32_MAX;
    for (unsigned i = 0; i < size; ++i) {
        crc ^= p[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? UINT32_C(0xedb88320) : 0);
    }
    put(p+16,4,~crc);
}

enum { BLOCK_IO = TABLE + 768, MEDIA = BLOCK_IO + 64, DISK_HANDLE = TABLE+920, DISK_PATH = TABLE+944, MEDIA_ID = 1,
       LOCATE = THUNK + 9, READ_BLOCKS, WRITE_BLOCKS, LOCATE_HANDLES, OPEN_VOLUME, FILE_OPEN, FILE_CLOSE, FILE_READ, FILE_WRITE, FILE_GET_POSITION, FILE_SET_POSITION, FILE_GET_INFO, LOCATE_HANDLE,
       FS = TABLE+1280, ROOT_FILE = TABLE+1312, PROBE_FILE = TABLE+1440, BLOCK_SIZE = 512 };
#define EFI_ERROR_CODE(n) ((UINT64_C(1)<<63) | (n))

static const uint8_t block_guid[] = {
    0x21,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
};
static const uint8_t path_guid[16] = {
    0x91,0x6e,0x57,0x09,0x3f,0x6d,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
};
/* Hardware vendor node with a stable fixture GUID, then End Entire. */
static const uint8_t disk_path[] = {
    1,4,20,0, 0x8e,0xeb,0x77,0x3a,0x93,0x4a,0x50,0x40,
    0xa2,0x28,0x67,0x24,0x59,0x01,0x26,0xc1, 0x7f,0xff,4,0
};

static uint64_t disk_interface(const uint8_t *guid) {
    static const uint8_t fs_guid[16] = {
        0x22,0x5b,0x4e,0x96,0x59,0x64,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
    };
    if (!memcmp(guid,fs_guid,16)) return FS;
    if (!memcmp(guid,block_guid,16)) return BLOCK_IO;
    if (!memcmp(guid,path_guid,16)) return DISK_PATH;
    return 0;
}

/* Single image loaded from memory. All pointers below are guest addresses. */
static uint64_t open_protocol(const SkrMachine *ram, const uint64_t r[16]) {
    static const uint8_t loaded_guid[16] = {
        0xa1,0x31,0x1b,0x5b,0x62,0x95,0xd2,0x11,0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b
    };
    const uint64_t invalid = (UINT64_C(1)<<63) | 2;
    const uint64_t unsupported = (UINT64_C(1)<<63) | 3;
    uint64_t controller, attr;
    const uint8_t *guid;
    uint8_t *out;
    if (r[4] > UINT64_MAX-55 || skr_machine_read_le(ram,r[4]+40,8,&controller) ||
        skr_machine_read_le(ram,r[4]+48,4,&attr) || !r[1] || !r[2] ||
        skr_machine_ram_span(ram,r[2],16,SKR_MACHINE_READ,&guid)) return invalid;
    if (attr != 1 && attr != 2 && attr != 4 && attr != 8 && attr != 16 &&
        attr != 32 && attr != 48) return invalid;
    if (attr != 4 && (!r[8] || skr_machine_ram_write_span(ram,r[8],8,&out))) return invalid;
    if ((attr >= 8 && !r[9]) || ((attr == 8 || attr == 16 || attr == 48) && !controller) ||
        (attr == 8 && controller == r[1])) return invalid;
    if (r[1] != IMAGE_HANDLE && r[1] != DISK_HANDLE) return invalid;
    if (r[1] == DISK_HANDLE && attr == 2 && r[9] == IMAGE_HANDLE && !controller) {
        uint64_t address = disk_interface(guid);
        put(out,8,address);
        return address ? 0 : unsupported;
    }
    if (r[1] != IMAGE_HANDLE || memcmp(guid,loaded_guid,16) || attr != 2 ||
        r[9] != IMAGE_HANDLE || controller) {
        if (attr != 4) put(out,8,0);
        return unsupported;
    }
    put(out,8,LOADED_IMAGE);
    return 0;
}

enum { DEFAULT_STEPS = 4096, MAX_STEPS = 65536 };

/* Experimental capture of OutputString only. Keep the CHAR16 transcript in
 * guest order and escape control characters when presenting it to the host. */
static uint64_t locate_volume(const SkrMachine *ram, const uint64_t r[16]) {
    const uint8_t *guid;
    uint8_t *out;
    if (skr_machine_ram_span(ram,r[1],16,SKR_MACHINE_READ,&guid) ||
        skr_machine_ram_write_span(ram,r[8],8,&out)) return EFI_ERROR_CODE(2);
    uint64_t address = disk_interface(guid);
    if (r[2] || !address) return EFI_ERROR_CODE(14);
    put(out,8,address);
    return 0;
}

/* LocateHandle uses the caller's storage; BufferSize counts bytes on x64. */
static uint64_t locate_handle(const SkrMachine *ram, const uint64_t r[16]) {
    uint64_t capacity, address;
    uint8_t *size, *buffer;
    const uint8_t *guid;
    if (r[1] > 2) return EFI_ERROR_CODE(2);
    if (r[1] != 2) return EFI_ERROR_CODE(3);
    if (r[4] > UINT64_MAX-40 || skr_machine_read_le(ram,r[4]+40,8,&address) ||
        skr_machine_read_le(ram,r[9],8,&capacity) ||
        skr_machine_ram_write_span(ram,r[9],8,&size) ||
        skr_machine_ram_span(ram,r[2],16,SKR_MACHINE_READ,&guid)) return EFI_ERROR_CODE(2);
    if (!disk_interface(guid)) return EFI_ERROR_CODE(14);
    if (capacity < 8) {
        put(size,8,8);
        return EFI_ERROR_CODE(5);
    }
    if ((address >= r[9] ? address-r[9] : r[9]-address) < 8 ||
        skr_machine_ram_write_span(ram,address,8,&buffer)) return EFI_ERROR_CODE(2);
    put(buffer,8,DISK_HANDLE);
    put(size,8,8);
    return 0;
}

/* ByProtocol returns a caller-owned list released with the existing FreePool. */
static uint64_t locate_disk_handles(SkrEfiPages *pages, const uint64_t r[16]) {
    const SkrMachine *ram = pages->machine;
    uint64_t output;
    uint8_t *count, *buffer;
    const uint8_t *guid;
    if (r[1] != 2 || r[4] > UINT64_MAX-40 ||
        skr_machine_read_le(ram,r[4]+40,8,&output) ||
        skr_machine_ram_write_span(ram,r[9],8,&count) ||
        skr_machine_ram_write_span(ram,output,8,&buffer) ||
        skr_machine_ram_span(ram,r[2],16,SKR_MACHINE_READ,&guid))
        return EFI_ERROR_CODE(2);
    if ((output >= r[9] ? output-r[9] : r[9]-output) < 8) return EFI_ERROR_CODE(2);
    if (!disk_interface(guid)) return EFI_ERROR_CODE(14);
    uint64_t args[16] = {[1]=2,[2]=8,[8]=output};
    uint64_t status = skr_efi_call_page_service(pages,SKR_EFI_ALLOCATE_POOL_SLOT,args);
    if (status) return status;
    uint64_t list;
    if (skr_machine_read_le(ram,output,8,&list) ||
        skr_machine_write_le(ram,list,8,DISK_HANDLE)) return EFI_ERROR_CODE(7);
    put(count,8,1);
    return 0;
}

/* One live root and one reader for the fixed FAT12 fixture per launch. */
typedef struct {
    unsigned root_open, root_at_end, file_open;
    size_t offset, length;
    uint64_t position;
} FixtureFiles;

static unsigned fat_word(const uint8_t *p) {
    return p[0] | (unsigned)p[1]<<8;
}

static void file_time(uint8_t *out, unsigned date, unsigned time) {
    put(out,2,1980 + (date>>9));
    out[2] = (date>>5) & 15;
    out[3] = date & 31;
    out[4] = time>>11;
    out[5] = (time>>5) & 63;
    out[6] = (time & 31)*2;
    put(out+12,2,0x07ff); /* FAT local time, timezone unspecified. */
}

static uint64_t write_fixture_info(const SkrMachine *ram, uint64_t size_addr, uint64_t buffer) {
    enum { name_offset = 80, info_size = name_offset + 2*(5+1+3+1) };
    uint64_t capacity;
    uint8_t *size, *info;
    if (skr_machine_read_le(ram,size_addr,8,&capacity) ||
        skr_machine_ram_write_span(ram,size_addr,8,&size)) return EFI_ERROR_CODE(2);
    if (capacity < info_size) {
        put(size,8,info_size);
        return EFI_ERROR_CODE(5);
    }
    if (skr_machine_ram_write_span(ram,buffer,info_size,&info)) return EFI_ERROR_CODE(2);
    const uint8_t *entry = volume + 2*BLOCK_SIZE;
    memset(info,0,info_size);
    put(info,8,info_size);
    memcpy(info+8,entry+28,4); /* FAT size is a little-endian UINT32. */
    put(info+16,8,fat_word(volume+11)*volume[13]); /* One allocated cluster. */
    file_time(info+24,fat_word(entry+16),fat_word(entry+14));
    file_time(info+40,fat_word(entry+18),0);
    file_time(info+56,fat_word(entry+24),fat_word(entry+22));
    put(info+72,8,entry[11]);
    for (unsigned i=0;i<5;++i) info[name_offset+2*i] = entry[i];
    info[name_offset+10] = '.';
    for (unsigned i=0;i<3;++i) info[name_offset+12+2*i] = entry[8+i];
    put(size,8,info_size);
    return 0;
}

static uint64_t fixture_file_call(FixtureFiles *files, const SkrMachine *ram,
                                  unsigned method, const uint64_t r[16]) {
    uint8_t *out;
    if (method == OPEN_VOLUME) {
        if (r[1] != FS || skr_machine_ram_write_span(ram,r[2],8,&out)) return EFI_ERROR_CODE(2);
        if (files->root_open) return EFI_ERROR_CODE(9);
        put(out,8,ROOT_FILE);
        files->root_open = 1;
        files->root_at_end = 0;
        return 0;
    }
    int root = r[1] == ROOT_FILE && files->root_open;
    int file = r[1] == PROBE_FILE && files->file_open;
    if (!root && !file) return EFI_ERROR_CODE(2);
    if (method == FILE_GET_INFO) {
        static const uint8_t guid[16] = {
            0x92,0x6e,0x57,0x09,0x3f,0x6d,0xd2,0x11,0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b
        };
        const uint8_t *type;
        if (!file) return EFI_ERROR_CODE(3);
        if (skr_machine_ram_span(ram,r[2],16,SKR_MACHINE_READ,&type)) return EFI_ERROR_CODE(2);
        if (memcmp(type,guid,sizeof guid)) return EFI_ERROR_CODE(3);
        return write_fixture_info(ram,r[8],r[9]);
    }
    if (method == FILE_CLOSE) {
        if (root) files->root_open = 0;
        else files->file_open = 0;
        return 0;
    }
    if (method == FILE_GET_POSITION) {
        if (root) return EFI_ERROR_CODE(3);
        if (skr_machine_ram_write_span(ram,r[2],8,&out)) return EFI_ERROR_CODE(2);
        put(out,8,files->position);
        return 0;
    }
    if (method == FILE_SET_POSITION) {
        if (root) {
            if (r[2]) return EFI_ERROR_CODE(3);
            files->root_at_end = 0;
            return 0;
        }
        files->position = r[2] == UINT64_MAX ? files->length : r[2];
        return 0;
    }
    if (method == FILE_WRITE) return EFI_ERROR_CODE(8);
    if (method == FILE_OPEN) {
        if (!root) return EFI_ERROR_CODE(3);
        if (r[9] == 3 || r[9] == (UINT64_C(1)<<63 | 3)) return EFI_ERROR_CODE(8);
        if (r[9] != 1 || skr_machine_ram_write_span(ram,r[2],8,&out)) return EFI_ERROR_CODE(2);
        /* The fixture has a single root directory entry and a single data cluster. */
        const uint8_t *entry = volume + 2*BLOCK_SIZE;
        uint8_t name[10];
        memcpy(name,entry,5);
        name[5] = '.';
        memcpy(name+6,entry+8,3);
        name[9] = 0;
        for (unsigned i=0; i<sizeof name; ++i) {
            uint64_t unit;
            if (r[8] > UINT64_MAX-2*i || skr_machine_read_le(ram,r[8]+2*i,2,&unit))
                return EFI_ERROR_CODE(2);
            if (unit >= 'a' && unit <= 'z') unit -= 'a'-'A';
            if (unit != name[i]) return EFI_ERROR_CODE(14);
        }
        if (files->file_open) return EFI_ERROR_CODE(9);
        unsigned cluster = entry[26] | (unsigned)entry[27]<<8;
        size_t length = entry[28] | (uint32_t)entry[29]<<8 |
                        (uint32_t)entry[30]<<16 | (uint32_t)entry[31]<<24;
        if (cluster < 2 || cluster-2 >= sizeof volume/BLOCK_SIZE-3 || length > BLOCK_SIZE)
            return EFI_ERROR_CODE(10);
        files->offset = (3u+cluster-2u)*BLOCK_SIZE;
        files->length = length;
        files->position = 0;
        files->file_open = 1;
        put(out,8,PROBE_FILE);
        return 0;
    }
    if (method == FILE_READ && root) {
        if (files->root_at_end) {
            if (skr_machine_ram_write_span(ram,r[2],8,&out)) return EFI_ERROR_CODE(2);
            put(out,8,0);
            return 0;
        }
        uint64_t status = write_fixture_info(ram,r[2],r[8]);
        if (!status) files->root_at_end = 1;
        return status;
    }
    if (!file) return EFI_ERROR_CODE(3);
    uint64_t requested;
    if (skr_machine_read_le(ram,r[2],8,&requested) ||
        skr_machine_ram_write_span(ram,r[2],8,&out)) return EFI_ERROR_CODE(2);
    if (files->position > files->length) return EFI_ERROR_CODE(7);
    size_t count = files->length-(size_t)files->position;
    if (requested < count) count = (size_t)requested;
    if (count) {
        uint8_t *dst;
        if (skr_machine_ram_write_span(ram,r[8],count,&dst)) return EFI_ERROR_CODE(2);
        memcpy(dst,volume+files->offset+files->position,count);
    }
    put(out,8,count);
    files->position += count;
    return 0;
}

static uint64_t volume_transfer(const SkrMachine *ram, const uint64_t r[16], int write) {
#ifdef SKR_TEST_FRAGMENT_VOLUME
    const uint8_t *media = fragment_volume;
    const size_t sectors = sizeof fragment_volume / BLOCK_SIZE;
#elif defined(SKR_TEST_SUBDIR_VOLUME)
    const uint8_t *media = subdir_volume;
    const size_t sectors = sizeof subdir_volume / BLOCK_SIZE;
#else
    const uint8_t *media = volume;
    const size_t sectors = sizeof volume / BLOCK_SIZE;
#endif
    uint64_t buffer;
    if (r[1] != BLOCK_IO || r[4] > UINT64_MAX-40 ||
        skr_machine_read_le(ram,r[4]+40,8,&buffer)) return EFI_ERROR_CODE(2);
    if ((uint32_t)r[2] != MEDIA_ID) return EFI_ERROR_CODE(13);
    if (write) return EFI_ERROR_CODE(8);
    if (r[9] % BLOCK_SIZE) return EFI_ERROR_CODE(4);
    if (r[8] >= sectors || r[9]/BLOCK_SIZE > sectors-r[8]) return EFI_ERROR_CODE(2);
    if (!r[9]) return 0;
    uint8_t *dst;
    if (skr_machine_ram_write_span(ram,buffer,(size_t)r[9],&dst)) return EFI_ERROR_CODE(2);
    memcpy(dst,media+r[8]*BLOCK_SIZE,(size_t)r[9]);
    return 0;
}

enum { CON_OUT = TABLE + 640, OUTPUT_THUNK = THUNK + 7, MAX_TEXT = 4096 };
typedef struct {
    uint16_t units[MAX_TEXT];
    size_t used;
} TextOutput;

static uint64_t output_string(TextOutput *out, const SkrMachine *ram,
                              uint64_t self, uint64_t address) {
    const uint64_t device_error = (UINT64_C(1) << 63) | 7;
    size_t end = out->used;
    if (self != CON_OUT || !address || (address & 1)) return device_error;
    for (;;) {
        uint64_t unit;
        if (skr_machine_read_le(ram,address,2,&unit)) return device_error;
        if (!unit) {
            out->used = end;
            return 0;
        }
        if (end == MAX_TEXT || address > UINT64_MAX - 2) return device_error;
        out->units[end++] = (uint16_t)unit;
        address += 2;
    }
}

static void print_text(const TextOutput *out) {
    if (!out->used) return;
    fputs("EFI ConOut: ",stdout);
    for (size_t i = 0; i < out->used; ++i) {
        unsigned c = out->units[i];
        if (c == '\\') fputs("\\\\",stdout);
        else if (c >= 32 && c <= 126) putchar((int)c);
        else printf("\\u%04x",c);
    }
    putchar('\n');
}

/* The first leaf covers [0,2 MiB). Each additional leaf is a charged,
 * supervisor-owned physical page with no guest virtual alias. */
static unsigned extra_leaves(unsigned pages) {
    if (pages <= 64) return 0;
    return (UPPER_ARENA + pages * PAGE - 1) / MAPPING_END;
}

static int launch(SkrPe64Image *image, uint8_t *arena, unsigned arena_pages, unsigned budget, TextOutput *out) {
    uint8_t pt[4*PAGE] = {0}, tables[PAGE] = {0}, thunks[PAGE] = {0};
    uint8_t stack[PAGE] = {0};
    unsigned arena_bytes = arena_pages * PAGE;
    /* Larger explicit reservations live above the low PE relocation window. */
    unsigned arena_base = arena_pages > (SKR_PE64_EFI_RELOCATION_BASE - ARENA) / PAGE
                        ? UPPER_ARENA : ARENA;
    unsigned leaves = extra_leaves(arena_pages);
    unsigned leaf_base = arena_base + arena_bytes;
    uint8_t *leaf_tables = arena + arena_bytes;
    _Static_assert(UPPER_ARENA + SKR_EFI_MAX_PAGES * PAGE + 32 * PAGE < SKR_X64_LAPIC_BASE,
                   "upper RAM must stay below MMIO");
    SkrMachine cpu = {0}, service_ram = {0};
    SkrEfiPages pages = {0};
    SkrX64Lapic lapic = {0};
    enum { R = SKR_MACHINE_READ, W = SKR_MACHINE_WRITE, X = SKR_MACHINE_EXECUTE };
    if (image->base < ARENA || image->base >= MAPPING_END ||
        (image->base < arena_base + arena_bytes &&
         (image->base >= arena_base || image->size > arena_base - image->base)) ||
        image->size > MAPPING_END - image->base) {
        fprintf(stderr,"EFI image outside available page-table range\n");
        return 2;
    }
    if (skr_machine_map_ram(&cpu,PT,pt,sizeof pt,R|W) ||
        skr_machine_map_ram(&cpu,TABLE,tables,sizeof tables,R) ||
        skr_machine_map_ram(&cpu,THUNK,thunks,sizeof thunks,R|X) ||
        skr_machine_map_ram(&cpu,STACK,stack,sizeof stack,R|W) ||
        skr_machine_map_ram(&cpu,arena_base,arena,arena_bytes,R|W) ||
        skr_machine_map_ram(&service_ram,STACK,stack,sizeof stack,R|W) ||
        skr_efi_pages_map(&pages,&service_ram,arena_base,arena,arena_pages) ||
        skr_x64_lapic_map(&lapic,&cpu,SKR_X64_LAPIC_BASE)) return 2;

    if (leaves && skr_machine_map_ram(&cpu,leaf_base,leaf_tables,leaves*PAGE,R|W)) return 2;
    for (unsigned leaf = 1; leaf <= leaves; ++leaf)
        put(pt+2*PAGE+8*leaf,8,(leaf_base+(leaf-1)*PAGE)|7);
    for (unsigned i = 0; i < 3; ++i) put(pt+i*PAGE,8,(PT+(i+1)*PAGE)|7);
    const unsigned mapped[] = { TABLE, THUNK, STACK };
    for (unsigned i = 0; i < sizeof mapped/sizeof mapped[0]; ++i) {
        unsigned addr = mapped[i];
        uint64_t flags = addr == STACK ? 7 : 5;
        if (addr != THUNK) flags |= UINT64_C(1)<<63;
        put(pt+3*PAGE+8*(addr/PAGE),8,addr|flags);
    }
    for (unsigned offset = 0; offset < arena_bytes; offset += PAGE) {
        unsigned addr = arena_base + offset;
        unsigned leaf = addr / MAPPING_END;
        uint8_t *table = leaf ? leaf_tables + (leaf-1)*PAGE : pt+3*PAGE;
        put(table+8*((addr/PAGE)%512),8,addr | 7 | (UINT64_C(1)<<63));
    }
    /* The parser bounds headers by the file, image and first section.
     * Expose only those bytes, including on the final partial page. */
    if (skr_machine_map_ram(&cpu,image->base,image->bytes,image->header_size,R) ||
        skr_machine_map_ram(&service_ram,image->base,image->bytes,image->header_size,R))
        return 2;
    for (size_t offset = 0; offset < image->header_size; offset += PAGE) {
        uint64_t addr = image->base + offset;
        put(pt+3*PAGE+8*(addr/PAGE),8,addr | 5 | (UINT64_C(1)<<63));
    }
    for (size_t i = 0; i < image->section_count; ++i) {
        const SkrPe64Section *section = &image->sections[i];
        if (section->base % PAGE) {
            fprintf(stderr,"EFI section requires a page-aligned start\n");
            return 2;
        }
        int writable = (section->permissions & SKR_PE64_SECTION_WRITE) != 0;
        int executable = (section->permissions & SKR_PE64_SECTION_EXECUTE) != 0;
        unsigned permissions = R | (writable ? W : 0) | (executable ? X : 0);
        size_t extent = executable ? section->file_size : section->size;
        if (skr_machine_map_ram(&cpu,section->base,section->bytes,extent,permissions) ||
            skr_machine_map_ram(&service_ram,section->base,section->bytes,extent,permissions & ~X))
            return 2;
        uint64_t flags = 5 | (writable ? 2 : 0);
        if (!executable) flags |= UINT64_C(1) << 63;
        for (size_t offset = 0; offset < extent; offset += PAGE) {
            uint64_t addr = section->base + offset;
            put(pt+3*PAGE+8*(addr/PAGE),8,addr|flags);
        }
    }
    const unsigned bs = 128;
    put(tables+64,8,CON_OUT);
    put(tables+(CON_OUT-TABLE)+8,8,OUTPUT_THUNK);
    thunks[7] = 0xc3;
    put(tables+96,8,TABLE+bs);
    put(tables+(FS-TABLE),8,0x10000);
    put(tables+(FS-TABLE)+8,8,OPEN_VOLUME);
    const unsigned file_handles[] = {ROOT_FILE,PROBE_FILE};
    for (unsigned i=0;i<2;++i) {
        uint8_t *protocol = tables+(file_handles[i]-TABLE);
        put(protocol,8,0x10000);
        put(protocol+8,8,FILE_OPEN);
        put(protocol+16,8,FILE_CLOSE);
        put(protocol+32,8,FILE_READ);
        put(protocol+40,8,FILE_WRITE);
        put(protocol+48,8,FILE_GET_POSITION);
        put(protocol+56,8,FILE_SET_POSITION);
        put(protocol+64,8,FILE_GET_INFO);
    }
    for (unsigned method=OPEN_VOLUME;method<=FILE_GET_INFO;++method) thunks[method-THUNK]=0xc3;
    memcpy(tables+(DISK_PATH-TABLE),disk_path,sizeof disk_path);
    put(tables+bs+0xb0,8,LOCATE_HANDLE);
    thunks[LOCATE_HANDLE-THUNK] = 0xc3;
    put(tables+bs+0x138,8,LOCATE_HANDLES);
    thunks[LOCATE_HANDLES-THUNK] = 0xc3;
    put(tables+bs+0x140,8,LOCATE);
    uint8_t *block = tables + (BLOCK_IO-TABLE);
    put(block,8,0x10000); /* EFI_BLOCK_IO_PROTOCOL_REVISION */
    put(block+8,8,MEDIA);
    put(block+24,8,READ_BLOCKS);
    put(block+32,8,WRITE_BLOCKS);
    uint8_t *media = tables + (MEDIA-TABLE);
    put(media,4,MEDIA_ID);
    media[5] = 1; /* MediaPresent */
    media[7] = 1; /* ReadOnly */
    put(media+12,4,BLOCK_SIZE);
    put(media+24,8,sizeof volume/BLOCK_SIZE-1);
    thunks[LOCATE-THUNK] = thunks[READ_BLOCKS-THUNK] = thunks[WRITE_BLOCKS-THUNK] = 0xc3;
    for (unsigned i = 0; i < 3; ++i) {
        put(tables+bs+40+8*i,8,THUNK+i);
        thunks[i] = 0xc3;
    }
    put(tables+bs+0x118,8,THUNK+3);
    thunks[3] = 0xc3;
    put(tables+bs+SKR_EFI_ALLOCATE_POOL_SLOT,8,THUNK+5);
    put(tables+bs+SKR_EFI_FREE_POOL_SLOT,8,THUNK+6);
    thunks[5] = thunks[6] = 0xc3;
    uint8_t *loaded = tables + (LOADED_IMAGE - TABLE);
    put(loaded,4,0x1000);
    put(loaded+16,8,TABLE);
    put(loaded+64,8,image->base);
    put(loaded+72,8,image->size);
    put(loaded+80,4,1); /* EfiLoaderCode */
    put(loaded+84,4,2); /* EfiLoaderData */
    header(tables,UINT64_C(0x5453595320494249),120);
    header(tables+bs,UINT64_C(0x56524553544f4f42),376);
    /* User code/data descriptors for the System runner's CPL3 profile. */
    put(tables+1024+8,8,UINT64_C(0x00affa000000ffff) | (UINT64_C(1)<<40));
    put(tables+1024+16,8,UINT64_C(0x00cff2000000ffff) | (UINT64_C(1)<<40));
    put(stack+PAGE-40,8,END);
    SkrX64MmuConfig paging = {.cr3=PT,.physical_address_bits=48,.write_protect=1,.nx_enabled=1};
    SkrX64SystemConfig sys = {.lapic=&lapic,.idt={.gdtr_loaded=1,.gdtr_base=TABLE+1024,.gdtr_limit=23}};
    SkrX64SystemState state = {.rip=image->entry,.rflags=2,.cs=11,.ss=19,.segments_loaded=1,
        .registers={[1]=IMAGE_HANDLE,[2]=TABLE,[4]=STACK+PAGE-40}};
    size_t retired = 0;
    FixtureFiles files = {0};
    unsigned calls[3] = {0};
    for (unsigned step = 0; step <= budget; ++step) {
        if (state.rip == END) {
            printf("EFI return 0x%" PRIx64 ", AllocatePages=%u FreePages=%u GetMemoryMap=%u key=%" PRIu64 "\n",
                   state.registers[0],calls[0],calls[1],calls[2],pages.key);
            return state.registers[0] || state.registers[4] != STACK+PAGE-32;
        }
        if (step == budget) break;
        if (state.rip >= OPEN_VOLUME && state.rip <= FILE_GET_INFO) {
            state.registers[0] = fixture_file_call(&files,&service_ram,(unsigned)state.rip,state.registers);
        } else if (state.rip == LOCATE_HANDLE) {
            state.registers[0] = locate_handle(&service_ram,state.registers);
        } else if (state.rip == LOCATE_HANDLES) {
            state.registers[0] = locate_disk_handles(&pages,state.registers);
        } else if (state.rip == LOCATE) {
            state.registers[0] = locate_volume(&service_ram,state.registers);
        } else if (state.rip == READ_BLOCKS || state.rip == WRITE_BLOCKS) {
            state.registers[0] = volume_transfer(&service_ram,state.registers,state.rip == WRITE_BLOCKS);
        } else if (state.rip == OUTPUT_THUNK) {
            state.registers[0] = output_string(out,&service_ram,state.registers[1],state.registers[2]);
        } else if (state.rip == THUNK+5 || state.rip == THUNK+6) {
            unsigned slot = state.rip == THUNK+5 ? SKR_EFI_ALLOCATE_POOL_SLOT : SKR_EFI_FREE_POOL_SLOT;
            state.registers[0] = skr_efi_call_page_service(&pages,slot,state.registers);
        } else if (state.rip == THUNK+3) {
            state.registers[0] = open_protocol(&service_ram,state.registers);
        } else if (state.rip >= THUNK && state.rip < THUNK+3) {
            unsigned i = (unsigned)(state.rip-THUNK);
            ++calls[i];
            state.registers[0] = skr_efi_call_page_service(&pages,40+8*i,state.registers);
        } else if (state.rip < image->code_start || state.rip-image->code_start >= image->code_size) {
            fprintf(stderr,"EFI stopped at 0x%" PRIx64 " after %zu instructions: outside code\n",
                    state.rip, retired);
            return 2;
        }
        SkrX64RunResult result;
        SkrX64RunStatus status = skr_x64_run_system(&cpu,&paging,&sys,THUNK,
            image->code_start+image->code_size-THUNK,&state,1,SKR_X64_RUN_REFERENCE,&result);
        retired += result.instructions;
        if (status != SKR_X64_RUN_BUDGET_EXHAUSTED) {
            fprintf(stderr,"EFI stopped at 0x%" PRIx64 " after %zu instructions: %s (opcode 0x%x)\n",
                    result.guest_pc,retired,skr_x64_run_status_name(status),result.stop_opcode);
            return 2;
        }
    }
    fprintf(stderr,"EFI step budget %u exhausted after %zu instructions at 0x%" PRIx64 "\n",
            budget,retired,state.rip);
    return 2;
}

/* Preflight only the declared image allocation. The EFI loader still validates
 * the complete file, including section placement, permissions and directories. */
static uint32_t read32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}

static int load_file(FILE *f, size_t budget, SkrPe64Image *image) {
    if (fseek(f,0,SEEK_END)) return 0;
    long length = ftell(f);
    if (length < 0 || fseek(f,0,SEEK_SET)) return 0;
    if ((unsigned long)length > SKR_PE64_MAX_FILE_BYTES) {
        fprintf(stderr,"EFI file exceeds %u bytes\n",(unsigned)SKR_PE64_MAX_FILE_BYTES);
        return 0;
    }
    size_t n = (size_t)length;
    if (n < 64) { fprintf(stderr,"truncated DOS header\n"); return 0; }
    uint8_t *file = malloc(n);
    if (!file) return 0;
    int ok = 0;
    if (fread(file,1,n,f) != n || fgetc(f) != EOF || ferror(f)) {
        fprintf(stderr,"EFI file read failed or length changed\n");
        goto done;
    }
    size_t pe = read32(file+60);
    if (memcmp(file,"MZ",2) || pe < 64 || pe > n || n-pe < 24 ||
        memcmp(file+pe,"PE\0\0",4)) goto invalid;
    const uint8_t *opt = file+pe+24;
    size_t opt_size = file[pe+20] | (unsigned)file[pe+21]<<8;
    if (opt_size < 60 || opt_size > n-pe-24 || opt[0] != 0x0b || opt[1] != 2) goto invalid;
    uint32_t required = read32(opt+56);
    if (required > budget) {
        fprintf(stderr,"EFI SizeOfImage=%" PRIu32 " exceeds image budget=%zu bytes\n",required,budget);
        goto done;
    }
    SkrPe64Status status = skr_pe64_load_efi_application(file,n,image);
    if (status != SKR_PE64_OK)
        fprintf(stderr,"EFI PE loader: %s\n",skr_pe64_status_name(status));
    ok = status == SKR_PE64_OK;
    goto done;
invalid:
    fprintf(stderr,"invalid EFI PE32+ header\n");
done:
    free(file);
    return ok;
}

int main(int argc, char **argv) {
    if (argc < 3 || argc > 5) { fprintf(stderr,"usage: %s RAM-limit-KiB fixture.efi [arena-pages [step-budget]]\n",argv[0]); return 2; }
    char *end;
    unsigned long arena_pages = 1;
    if (argc >= 4) {
        arena_pages = strtoul(argv[3],&end,10);
        if (!*argv[3] || *end || !arena_pages ||
            (arena_pages > 64 && arena_pages != SKR_EFI_MAX_PAGES)) {
            fprintf(stderr,"arena must contain 1..64 or exactly %u pages\n",SKR_EFI_MAX_PAGES);
            return 2;
        }
    }
    unsigned long budget = DEFAULT_STEPS;
    if (argc == 5) {
        budget = strtoul(argv[4],&end,10);
        if (!*argv[4] || *end || !budget || budget > MAX_STEPS) {
            fprintf(stderr,"EFI step budget must be 1..%u\n",MAX_STEPS);
            return 2;
        }
    }
    unsigned long limit = strtoul(argv[1],&end,10);
    const unsigned overhead = (7u + (unsigned)arena_pages + extra_leaves((unsigned)arena_pages)) * PAGE;
    const unsigned max_kib = (SKR_PE64_MAX_IMAGE_BYTES + overhead) / 1024;
    if (!*argv[1] || *end || limit < 40 || limit > max_kib || limit * 1024 < overhead) {
        fprintf(stderr,"EFI RAM limit must be 40..%u KiB\n",max_kib); return 2;
    }
    FILE *f = fopen(argv[2],"rb");
    if (!f) { perror(argv[2]); return 2; }
    SkrPe64Image image = {0};
    int loaded = load_file(f,limit*1024-overhead,&image);
    fclose(f);
    if (!loaded) return 2;
    uint8_t *arena = calloc(arena_pages + extra_leaves((unsigned)arena_pages),PAGE);
    TextOutput output = {0};
    int result = arena ? launch(&image,arena,(unsigned)arena_pages,(unsigned)budget,&output) : 2;
    print_text(&output);
    free(arena);
    skr_pe64_free(&image);
    return result;
}
