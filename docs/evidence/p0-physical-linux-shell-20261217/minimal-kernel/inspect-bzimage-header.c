#include "skrillex/linux_bzimage.h"
#include <assert.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
int main(int argc, char **argv) {
    assert(argc == 5);
    uint8_t header[SKR_LINUX_BZIMAGE_HEADER_BYTES], boot[SKR_LINUX_BOOT_PARAMS_BYTES];
    FILE *f = fopen(argv[1], "rb");
    assert(f && fread(header, 1, sizeof header, f) == sizeof header);
    assert(fclose(f) == 0);
    const uint64_t file_size = strtoull(argv[2], NULL, 10);
    const uint64_t initrd_size = strtoull(argv[3], NULL, 10);
    const uint64_t ram_size = strtoull(argv[4], NULL, 10) * 1024 * 1024;
    SkrLinuxBzImage info;
    int status = skr_linux_bzimage_inspect_header(header, sizeof header,
                                                (size_t)file_size, &info);
    assert(status == SKR_LINUX_BZIMAGE_OK);
    assert(info.relocatable_kernel && info.kernel_alignment &&
           !(info.kernel_alignment & (info.kernel_alignment - 1)) &&
           info.init_size >= info.protected_size);
    uint64_t load = info.preferred_address;
    const uint64_t align = info.kernel_alignment;
    if (load < 2 * 1024 * 1024 || load % align || load >= ram_size ||
        info.init_size > ram_size - load)
        load = (16 * 1024 * 1024 + align - 1) & ~(align - 1);
    assert(load < ram_size && info.init_size <= ram_size - load);
    uint64_t limit = (uint64_t)le32(header + 0x22c) + 1;
    if (limit > ram_size) limit = ram_size;
    assert(initrd_size && initrd_size <= limit);
    const uint64_t initrd_at = (limit - initrd_size) & ~(uint64_t)4095;
    assert(initrd_at && initrd_at >= load + info.init_size);
    const SkrLinuxE820Entry map[] = {
        {0, 1024 * 1024, SKR_LINUX_E820_RESERVED},
        {1024 * 1024, ram_size - 1024 * 1024, SKR_LINUX_E820_RAM}
    };
    const SkrLinuxBzImageOptions opts = {
        .command_line_address = 0x91000,
        .initrd_address = (uint32_t)initrd_at,
        .initrd_size = (uint32_t)initrd_size
    };
    int zero_status = skr_linux_bzimage_build_zero_page_options(
        header, sizeof header, (size_t)file_size, map, 2, &opts, boot);
    assert(zero_status == SKR_LINUX_BZIMAGE_OK);
    printf("{\"inspect_status\":%d,\"zero_page_status\":%d,"
           "\"protocol\":%u,\"xloadflags\":%u,\"relocatable\":%u,"
           "\"protected_offset\":%zu,\"protected_size\":%zu,"
           "\"payload_size\":%zu,\"init_size\":%u,\"alignment\":%u,"
           "\"preferred_address\":%" PRIu64 ",\"legacy_load\":%" PRIu64 ","
           "\"entry64\":%" PRIu64 ",\"ram_bytes\":%" PRIu64 ","
           "\"initrd_address\":%" PRIu64 ",\"initrd_size\":%" PRIu64 ","
           "\"cmdline_limit\":%u,\"guest_executed\":false}\n",
           status, zero_status, info.protocol_version, info.xloadflags,
           info.relocatable_kernel, info.protected_offset, info.protected_size,
           info.payload_size, info.init_size, info.kernel_alignment,
           info.preferred_address, load, load + 0x200, ram_size, initrd_at,
           initrd_size, le32(header + 0x238));
    return 0;
}
