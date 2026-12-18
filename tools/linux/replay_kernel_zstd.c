/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "replay_kernel_zstd.h"
#include "../../source/linux_direct_sha256.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zstd.h>

static uint32_t little32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void hash_text(const uint8_t *bytes, size_t size, char text[65]) {
    uint32_t words[8];
    sha256(bytes, size, words);
    for (unsigned i = 0; i < 8; ++i)
        (void)snprintf(text + i * 8, 9, "%08" PRIx32, words[i]);
}
static int fixed_address_requested(const char *command) {
    if (!command) return 0;
    while (*command) {
        while (*command == ' ' || *command == '\t') ++command;
        const char *word = command;
        while (*command && *command != ' ' && *command != '\t') ++command;
        const size_t n = (size_t)(command - word);
        if (n == 2 && !memcmp(word, "--", 2)) return 0;
        if (n == 7 && !memcmp(word, "nokaslr", 7)) return 1;
    }
    return 0;
}

int replay_kernel_zstd_prepare(ReplayKernelZstd *owner,
                               const uint8_t *bzimage, size_t size,
                               const char *cmdline) {
    if (!owner || owner->elf || !bzimage || !fixed_address_requested(cmdline)) {
        fprintf(stderr, "native-kernel-zstd requires a fresh owner and explicit nokaslr\n");
        return 0;
    }
    SkrLinuxBzImage info;
    if (skr_linux_bzimage_inspect_header(bzimage, size, size, &info) != SKR_LINUX_BZIMAGE_OK ||
        !info.relocatable_kernel || info.payload_size < 8 ||
        info.init_size > SKR_LINUX_KERNEL_ELF_MAX_BYTES ||
        info.preferred_address < UINT64_C(0x200000) ||
        info.preferred_address % UINT64_C(0x200000)) {
        fprintf(stderr, "native-kernel-zstd original boot header rejected\n");
        return 0;
    }
    const uint8_t *payload = bzimage + info.payload_offset;
    if (little32(payload) != UINT32_C(0xfd2fb528)) {
        fprintf(stderr, "native-kernel-zstd requires the declared standard Zstd payload\n");
        return 0;
    }
    const size_t frame = ZSTD_findFrameCompressedSize(payload, info.payload_size);
    if (ZSTD_isError(frame) || frame != info.payload_size - 4) {
        fprintf(stderr, "native-kernel-zstd rejects missing trailer or ambiguous frames\n");
        return 0;
    }
    const uint32_t output_size = little32(payload + frame);
    if (output_size < 64 || output_size > SKR_LINUX_KERNEL_ELF_MAX_BYTES ||
        output_size > info.init_size) {
        fprintf(stderr, "native-kernel-zstd output size exceeds the original reservation\n");
        return 0;
    }
    const unsigned long long declared = ZSTD_getFrameContentSize(payload, frame);
    if (declared == ZSTD_CONTENTSIZE_ERROR ||
        (declared != ZSTD_CONTENTSIZE_UNKNOWN && declared != output_size)) {
        fprintf(stderr, "native-kernel-zstd frame/trailer length mismatch\n");
        return 0;
    }
    uint8_t *elf = malloc(output_size);
    ZSTD_DCtx *decoder = ZSTD_createDCtx();
    if (!elf || !decoder) {
        free(elf); ZSTD_freeDCtx(decoder);
        return 0;
    }
    const size_t setting = ZSTD_DCtx_setParameter(decoder, ZSTD_d_windowLogMax, 27);
    const size_t decoded = ZSTD_isError(setting) ? setting :
        ZSTD_decompressDCtx(decoder, elf, output_size, payload, frame);
    ZSTD_freeDCtx(decoder);
    if (ZSTD_isError(decoded) || decoded != output_size) {
        fprintf(stderr, "native-kernel-zstd bounded native decompression failed\n");
        free(elf);
        return 0;
    }
    SkrLinuxKernelElf plan;
    const SkrLinuxKernelElfStatus status = skr_linux_kernel_elf_inspect(
        elf, output_size, info.preferred_address, info.init_size, &plan);
    if (status != SKR_LINUX_KERNEL_ELF_OK) {
        fprintf(stderr, "native-kernel-zstd: %s\n", skr_linux_kernel_elf_status_name(status));
        free(elf);
        return 0;
    }
    char bz_hash[65], payload_hash[65], elf_hash[65];
    hash_text(bzimage, size, bz_hash);
    hash_text(payload, info.payload_size, payload_hash);
    hash_text(elf, output_size, elf_hash);
    fprintf(stderr, "native-kernel-zstd library=%s bzimage-bytes=%zu bzimage-sha256=%s\n",
            ZSTD_versionString(), size, bz_hash);
    fprintf(stderr, "native-kernel-zstd payload-offset=%zu payload-bytes=%zu payload-sha256=%s"
                    " frame-bytes=%zu trailer-bytes=4\n",
            info.payload_offset, info.payload_size, payload_hash, frame);
    fprintf(stderr, "native-kernel-zstd elf-bytes=%" PRIu32 " elf-sha256=%s"
                    " fixed-base=%016" PRIx64 " entry=%016" PRIx64 " loads=%zu\n",
            output_size, elf_hash, info.preferred_address, plan.entry, plan.load_count);
    *owner = (ReplayKernelZstd){
        .elf = elf, .elf_size = output_size, .original_header = info, .plan = plan
    };
    return 1;
}

int replay_kernel_zstd_install(ReplayKernelZstd *owner, SkrMachine *machine) {
    if (!owner || !owner->elf) return 0;
    SkrLinuxKernelElf installed;
    const SkrLinuxKernelElfStatus status = skr_linux_kernel_elf_install(
        machine, owner->elf, owner->elf_size, owner->original_header.preferred_address,
        owner->original_header.init_size, &installed);
    if (status != SKR_LINUX_KERNEL_ELF_OK) {
        fprintf(stderr, "native-kernel-zstd install: %s\n", skr_linux_kernel_elf_status_name(status));
        return 0;
    }
    owner->plan = installed;
    for (size_t i = 0; i < installed.load_count; ++i) {
        const SkrLinuxKernelElfLoad *s = &installed.loads[i];
        fprintf(stderr, "native-kernel-zstd load=%zu file-offset=%" PRIu64
                        " physical=%016" PRIx64 " file-bytes=%" PRIu64
                        " memory-bytes=%" PRIu64 " flags=%u\n",
                i, s->file_offset, s->physical_address, s->file_size, s->memory_size, s->flags);
    }
    return 1;
}

void replay_kernel_zstd_close(ReplayKernelZstd *owner) {
    if (!owner) return;
    free(owner->elf);
    *owner = (ReplayKernelZstd){0};
}
