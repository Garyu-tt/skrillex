/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/elf64_image.h"

#include <stdlib.h>
#include <string.h>

/* System V gABI ELF headers and AMD64 psABI constants. */
enum {
    ELF_HEADER_SIZE = 64,
    ELF_PROGRAM_HEADER_SIZE = 56,
    ELF_PROGRAM_HEADER_LIMIT = SKR_ELF64_MAX_SEGMENTS,
    ELF_CLASS_64 = 2,
    ELF_LITTLE_ENDIAN = 1,
    ELF_CURRENT_VERSION = 1,
    ELF_SYSTEM_V_ABI = 0,
    ELF_GNU_ABI = 3,
    ELF_EXECUTABLE = 2,
    ELF_MACHINE_X86_64 = 62,
    ELF_PT_NULL = 0,
    ELF_PT_LOAD = 1,
    ELF_PT_NOTE = 4,
    ELF_PT_PHDR = 6,
    ELF_PT_GNU_EH_FRAME = 0x6474e550,
    ELF_PT_GNU_STACK = 0x6474e551,
    ELF_PT_GNU_RELRO = 0x6474e552,
    ELF_PT_GNU_PROPERTY = 0x6474e553,
    ELF_PT_GNU_SFRAME = 0x6474e554,
    ELF_PF_EXEC = 1,
    ELF_PF_WRITE = 2,
    ELF_PF_READ = 4,
    ELF_NT_GNU_PROPERTY_TYPE_0 = 5,
    ELF_GNU_NOTE_PREFIX_SIZE = 16,
    ELF_AMD64_ADDRESS_SIZE = 8,
    ELF_GNU_PROPERTY_WORD_ENTRY_SIZE = 16,
    ELF_GNU_PROPERTY_MAX_ENTRIES = 3,
    ELF_GNU_PROPERTY_X86_ISA_1_BASELINE = 1,
    ELF_GNU_PROPERTY_X86_FEATURE_2_X86 = 1,
    ELF_SFRAME_MAGIC = 0xdee2,
    ELF_SFRAME_VERSION = 3,
    ELF_SFRAME_AMD64_LE = 3,
    ELF_SFRAME_FLAGS_ALLOWED = 0x05,
    ELF_SFRAME_HEADER_SIZE = 28,
    ELF_SFRAME_INDEX_SIZE = 16,
    ELF_SFRAME_ATTRIBUTE_SIZE = 5,
    ELF_SFRAME_ROW_MIN_SIZE = 2,
    ELF_AMD64_PAGE_SIZE = 4096
};

static const uint32_t elf_gnu_property_x86_isa_1_needed = UINT32_C(0xc0008002);
static const uint32_t elf_gnu_property_x86_feature_2_used = UINT32_C(0xc0010001);
static const uint32_t elf_gnu_property_x86_isa_1_used = UINT32_C(0xc0010002);

static uint16_t le16(const uint8_t *bytes) {
    return (uint16_t)((uint16_t)bytes[0] | (uint16_t)bytes[1] << 8);
}

static uint32_t le32(const uint8_t *bytes) {
    return (uint32_t)le16(bytes) | (uint32_t)le16(bytes + 2) << 16;
}

static uint64_t le64(const uint8_t *bytes) {
    return (uint64_t)le32(bytes) | (uint64_t)le32(bytes + 4) << 32;
}

static int in_range(uint64_t offset, uint64_t count, size_t size) {
    return offset <= size && count <= size - offset;
}

static int valid_segment_alignment(uint64_t offset, uint64_t base, uint64_t alignment) {
    return alignment <= 1 ||
           (!(alignment & (alignment - 1)) && !((offset ^ base) & (alignment - 1)));
}

static SkrElf64Status decode_load(const uint8_t *program, size_t file_size,
                                  SkrElf64Segment *segment) {
    uint32_t flags = le32(program + 4);
    if (flags != ELF_PF_READ && flags != (ELF_PF_READ | ELF_PF_WRITE) &&
        flags != (ELF_PF_READ | ELF_PF_EXEC))
        return SKR_ELF64_UNSUPPORTED;

    uint64_t raw_offset = le64(program + 8);
    uint64_t base = le64(program + 16);
    uint64_t raw_size = le64(program + 32);
    uint64_t image_size = le64(program + 40);
    uint64_t alignment = le64(program + 48);
    if (!base || !image_size || raw_size > image_size ||
        (!raw_size && (flags & ELF_PF_EXEC)) ||
        (raw_size && !in_range(raw_offset, raw_size, file_size)))
        return SKR_ELF64_INVALID_FORMAT;
    if (!valid_segment_alignment(raw_offset, base, alignment))
        return SKR_ELF64_INVALID_FORMAT;

    const uint64_t max_address = UINT64_C(0x00007fffffffffff);
    if (image_size > SKR_ELF64_MAX_IMAGE_BYTES || base > max_address ||
        image_size - 1 > max_address - base)
        return SKR_ELF64_UNSUPPORTED;

    unsigned permissions = SKR_ELF64_SEGMENT_READ;
    if (flags & ELF_PF_WRITE) permissions |= SKR_ELF64_SEGMENT_WRITE;
    if (flags & ELF_PF_EXEC) permissions |= SKR_ELF64_SEGMENT_EXECUTE;
    *segment = (SkrElf64Segment){
        .base = base,
        .size = (size_t)image_size,
        .file_size = (size_t)raw_size,
        .permissions = permissions
    };
    return SKR_ELF64_OK;
}

static const SkrElf64Segment *find_file_mapping(const SkrElf64Image *image,
                                               const uint64_t raw_offsets[],
                                               uint64_t raw_offset, uint64_t size,
                                               uint64_t virtual_address) {
    for (size_t i = 0; i < image->segment_count; ++i) {
        const SkrElf64Segment *segment = &image->segments[i];
        if (raw_offset >= raw_offsets[i]) {
            uint64_t offset = raw_offset - raw_offsets[i];
            if (in_range(offset, size, segment->file_size) &&
                virtual_address == segment->base + offset)
                return segment;
        }
    }
    return NULL;
}

static SkrElf64Status validate_metadata_mapping(const SkrElf64Image *image,
                                                 const uint64_t raw_offsets[],
                                                 const uint8_t *program,
                                                 unsigned additional_permissions) {
    const SkrElf64Segment *segment = find_file_mapping(
        image, raw_offsets, le64(program + 8), le64(program + 32), le64(program + 16));
    if (!segment) return SKR_ELF64_INVALID_FORMAT;
    return (segment->permissions & ~additional_permissions) == SKR_ELF64_SEGMENT_READ
               ? SKR_ELF64_OK : SKR_ELF64_UNSUPPORTED;
}

static SkrElf64Status validate_gnu_property(const uint8_t *note, uint64_t note_size) {
    if (note_size < ELF_GNU_NOTE_PREFIX_SIZE || le32(note) != sizeof "GNU" ||
        le32(note + 8) != ELF_NT_GNU_PROPERTY_TYPE_0 || memcmp(note + 12, "GNU", sizeof "GNU"))
        return SKR_ELF64_INVALID_FORMAT;

    uint32_t descriptor_size = le32(note + 4);
    if (!descriptor_size || descriptor_size % ELF_AMD64_ADDRESS_SIZE ||
        descriptor_size != note_size - ELF_GNU_NOTE_PREFIX_SIZE)
        return SKR_ELF64_INVALID_FORMAT;

    /* A baseline requirement may be followed by the two GNU assembler usage notes. */
    const uint8_t *property = note + ELF_GNU_NOTE_PREFIX_SIZE;
    if (descriptor_size % ELF_GNU_PROPERTY_WORD_ENTRY_SIZE ||
        descriptor_size > ELF_GNU_PROPERTY_MAX_ENTRIES * ELF_GNU_PROPERTY_WORD_ENTRY_SIZE ||
        le32(property) != elf_gnu_property_x86_isa_1_needed)
        return SKR_ELF64_UNSUPPORTED;
    uint32_t previous_type = 0;
    for (size_t offset = 0; offset < descriptor_size; offset += ELF_GNU_PROPERTY_WORD_ENTRY_SIZE) {
        const uint8_t *entry = property + offset;
        uint32_t type = le32(entry);
        if (type <= previous_type || le32(entry + 4) != sizeof(uint32_t))
            return SKR_ELF64_INVALID_FORMAT;
        if (type != elf_gnu_property_x86_isa_1_needed &&
            type != elf_gnu_property_x86_feature_2_used && type != elf_gnu_property_x86_isa_1_used)
            return SKR_ELF64_UNSUPPORTED;
        uint32_t expected = type == elf_gnu_property_x86_feature_2_used
                              ? ELF_GNU_PROPERTY_X86_FEATURE_2_X86 : ELF_GNU_PROPERTY_X86_ISA_1_BASELINE;
        if (le32(entry + 8) != expected) return SKR_ELF64_UNSUPPORTED;
        previous_type = type;
    }
    return SKR_ELF64_OK;
}

static SkrElf64Status validate_sframe(const uint8_t *bytes, size_t size) {
    if (size < ELF_SFRAME_HEADER_SIZE || le16(bytes) != ELF_SFRAME_MAGIC)
        return SKR_ELF64_INVALID_FORMAT;
    if (bytes[2] != ELF_SFRAME_VERSION || (bytes[3] & ~ELF_SFRAME_FLAGS_ALLOWED) ||
        bytes[4] != ELF_SFRAME_AMD64_LE || bytes[7])
        return SKR_ELF64_UNSUPPORTED;

    /* The index and row offsets are relative to the end of the fixed header. */
    uint64_t function_count = le32(bytes + 8);
    uint64_t row_count = le32(bytes + 12);
    uint32_t row_size = le32(bytes + 16);
    uint32_t index_offset = le32(bytes + 20);
    uint32_t row_offset = le32(bytes + 24);
    if (!in_range(index_offset, function_count * ELF_SFRAME_INDEX_SIZE, row_offset) ||
        !in_range(row_offset, row_size, size - ELF_SFRAME_HEADER_SIZE) ||
        function_count * ELF_SFRAME_ATTRIBUTE_SIZE + row_count * ELF_SFRAME_ROW_MIN_SIZE > row_size)
        return SKR_ELF64_INVALID_FORMAT;
    return SKR_ELF64_OK;
}

static size_t initialized_size(const SkrElf64Segment *segment, size_t offset, size_t size) {
    if (offset >= segment->file_size) return 0;
    size_t available = segment->file_size - offset;
    return size < available ? size : available;
}

static SkrElf64Status split_relro_mapping(SkrElf64Image *image, uint64_t raw_offsets[],
                                         size_t index, uint64_t start, uint64_t end) {
    const SkrElf64Segment *segment = &image->segments[index];
    const uint64_t boundaries[] = {segment->base, start, end, segment->base + segment->size};
    SkrElf64Segment pieces[3];
    uint64_t piece_offsets[3];
    size_t count = 0;
    for (size_t part = 0; part < 3; ++part) {
        size_t size = (size_t)(boundaries[part + 1] - boundaries[part]);
        if (!size) continue;
        size_t offset = (size_t)(boundaries[part] - segment->base);
        size_t file_size = initialized_size(segment, offset, size);
        pieces[count] = (SkrElf64Segment){
            .base = boundaries[part],
            .size = size,
            .file_size = file_size,
            .permissions = part == 1 ? SKR_ELF64_SEGMENT_READ : segment->permissions
        };
        piece_offsets[count++] = file_size ? raw_offsets[index] + offset : 0;
    }

    if (count - 1 > SKR_ELF64_MAX_SEGMENTS - image->segment_count)
        return SKR_ELF64_UNSUPPORTED;
    size_t following = image->segment_count - index - 1;
    memmove(image->segments + index + count, image->segments + index + 1,
            following * sizeof *pieces);
    memmove(raw_offsets + index + count, raw_offsets + index + 1,
            following * sizeof *piece_offsets);
    memcpy(image->segments + index, pieces, count * sizeof *pieces);
    memcpy(raw_offsets + index, piece_offsets, count * sizeof *piece_offsets);
    image->segment_count += count - 1;
    return SKR_ELF64_OK;
}

static SkrElf64Status apply_relro(SkrElf64Image *image, uint64_t raw_offsets[],
                                 const uint8_t *program) {
    uint64_t offset = le64(program + 8);
    uint64_t base = le64(program + 16);
    uint64_t file_size = le64(program + 32);
    uint64_t size = le64(program + 40);
    for (size_t i = 0; i < image->segment_count; ++i) {
        const SkrElf64Segment *segment = &image->segments[i];
        if (base < segment->base || !in_range(base - segment->base, size, segment->size))
            continue;
        size_t delta = (size_t)(base - segment->base);
        if (offset < raw_offsets[i] || offset - raw_offsets[i] != delta ||
            file_size != initialized_size(segment, delta, (size_t)size))
            return SKR_ELF64_INVALID_FORMAT;
        if (segment->permissions != (SKR_ELF64_SEGMENT_READ | SKR_ELF64_SEGMENT_WRITE))
            return SKR_ELF64_UNSUPPORTED;

        uint64_t page_start = base - base % ELF_AMD64_PAGE_SIZE;
        uint64_t end = base + size;
        if (end % ELF_AMD64_PAGE_SIZE ||
            (i && image->segments[i - 1].base + image->segments[i - 1].size > page_start))
            return SKR_ELF64_UNSUPPORTED;
        uint64_t start = page_start < segment->base ? segment->base : page_start;
        return split_relro_mapping(image, raw_offsets, i, start, end);
    }
    return SKR_ELF64_INVALID_FORMAT;
}

static int image_output_is_empty(const SkrElf64Image *image) {
    if (!image || image->bytes || image->size || image->base || image->entry ||
        image->code_start || image->code_size || image->segment_count)
        return 0;
    for (size_t i = 0; i < SKR_ELF64_MAX_SEGMENTS; ++i) {
        const SkrElf64Segment *segment = &image->segments[i];
        if (segment->bytes || segment->base || segment->size || segment->file_size ||
            segment->permissions)
            return 0;
    }
    return 1;
}

SkrElf64Status skr_elf64_load(const uint8_t *file, size_t file_size,
                              SkrElf64Image *out) {
    if (!file || !image_output_is_empty(out)) return SKR_ELF64_INVALID_ARGUMENT;
    if (file_size > SKR_ELF64_MAX_FILE_BYTES) return SKR_ELF64_UNSUPPORTED;
    if (file_size < ELF_HEADER_SIZE || le32(file) != UINT32_C(0x464c457f))
        return SKR_ELF64_INVALID_FORMAT;
    if (file[4] != ELF_CLASS_64 || file[5] != ELF_LITTLE_ENDIAN ||
        file[6] != ELF_CURRENT_VERSION ||
        (file[7] != ELF_SYSTEM_V_ABI && file[7] != ELF_GNU_ABI) || file[8] != 0)
        return SKR_ELF64_UNSUPPORTED;
    if (le16(file + 16) != ELF_EXECUTABLE ||
        le16(file + 18) != ELF_MACHINE_X86_64 ||
        le32(file + 20) != ELF_CURRENT_VERSION || le32(file + 48) != 0)
        return SKR_ELF64_UNSUPPORTED;
    if (le16(file + 52) != ELF_HEADER_SIZE ||
        le16(file + 54) != ELF_PROGRAM_HEADER_SIZE)
        return SKR_ELF64_INVALID_FORMAT;

    uint16_t program_count = le16(file + 56);
    uint64_t program_offset = le64(file + 32);
    if (program_count > ELF_PROGRAM_HEADER_LIMIT) return SKR_ELF64_UNSUPPORTED;
    size_t program_size = (size_t)program_count * ELF_PROGRAM_HEADER_SIZE;
    if (!program_count || program_offset < ELF_HEADER_SIZE || program_offset % 8 ||
        !in_range(program_offset, program_size, file_size))
        return SKR_ELF64_INVALID_FORMAT;

    SkrElf64Image image = {.entry = le64(file + 24)};
    uint64_t raw_offsets[SKR_ELF64_MAX_SEGMENTS];
    uint64_t end = 0;
    const uint8_t *phdr = NULL;
    const uint8_t *eh_frame = NULL;
    const uint8_t *gnu_property = NULL;
    const uint8_t *relro = NULL;
    const uint8_t *sframe = NULL;
    int stack_seen = 0;
    const uint8_t *program = file + (size_t)program_offset;
    for (unsigned i = 0; i < program_count; ++i, program += ELF_PROGRAM_HEADER_SIZE) {
        switch (le32(program)) {
        case ELF_PT_NULL:
            break;
        case ELF_PT_LOAD: {
            SkrElf64Segment *segment = &image.segments[image.segment_count];
            SkrElf64Status status = decode_load(program, file_size, segment);
            if (status != SKR_ELF64_OK) return status;
            if (segment->base < end) return SKR_ELF64_INVALID_FORMAT;
            if (!image.segment_count) image.base = segment->base;
            end = segment->base + segment->size;
            if (end - image.base > SKR_ELF64_MAX_IMAGE_BYTES)
                return SKR_ELF64_UNSUPPORTED;

            uint64_t raw_offset = le64(program + 8);
            if (segment->file_size) {
                for (size_t j = 0; j < image.segment_count; ++j) {
                    if (image.segments[j].file_size &&
                        raw_offset < raw_offsets[j] + image.segments[j].file_size &&
                        raw_offsets[j] < raw_offset + segment->file_size)
                        return SKR_ELF64_INVALID_FORMAT;
                }
            }
            if (segment->permissions & SKR_ELF64_SEGMENT_EXECUTE) {
                if (image.code_size) return SKR_ELF64_UNSUPPORTED;
                image.code_start = segment->base;
                image.code_size = segment->file_size;
            }
            raw_offsets[image.segment_count++] = raw_offset;
            break;
        }
        case ELF_PT_NOTE:
            if (!in_range(le64(program + 8), le64(program + 32), file_size))
                return SKR_ELF64_INVALID_FORMAT;
            break;
        case ELF_PT_PHDR:
            if (phdr || image.segment_count || le64(program + 8) != program_offset ||
                le64(program + 32) != program_size || le64(program + 40) != program_size)
                return SKR_ELF64_INVALID_FORMAT;
            phdr = program;
            break;
        case ELF_PT_GNU_EH_FRAME: {
            if (le32(program + 4) != ELF_PF_READ) return SKR_ELF64_UNSUPPORTED;
            uint64_t raw_size = le64(program + 32);
            if (eh_frame || !raw_size || raw_size != le64(program + 40) ||
                !valid_segment_alignment(le64(program + 8), le64(program + 16),
                                         le64(program + 48)))
                return SKR_ELF64_INVALID_FORMAT;
            eh_frame = program;
            break;
        }
        case ELF_PT_GNU_STACK:
            if (stack_seen || le32(program + 4) != (ELF_PF_READ | ELF_PF_WRITE) ||
                le64(program + 8) || le64(program + 16) || le64(program + 24) ||
                le64(program + 32) || le64(program + 40) > SKR_ELF64_MAX_STACK_RESERVE_BYTES)
                return SKR_ELF64_UNSUPPORTED;
            stack_seen = 1;
            break;
        case ELF_PT_GNU_RELRO: {
            if (le32(program + 4) != ELF_PF_READ) return SKR_ELF64_UNSUPPORTED;
            uint64_t size = le64(program + 40);
            if (relro || !size || le64(program + 32) > size ||
                !valid_segment_alignment(le64(program + 8), le64(program + 16),
                                         le64(program + 48)))
                return SKR_ELF64_INVALID_FORMAT;
            relro = program;
            break;
        }
        case ELF_PT_GNU_PROPERTY:
        case ELF_PT_GNU_SFRAME: {
            if (le32(program + 4) != ELF_PF_READ) return SKR_ELF64_UNSUPPORTED;
            const uint8_t **descriptor = le32(program) == ELF_PT_GNU_PROPERTY
                                         ? &gnu_property : &sframe;
            uint64_t raw_offset = le64(program + 8);
            uint64_t base = le64(program + 16);
            uint64_t raw_size = le64(program + 32);
            if (*descriptor || !raw_size || raw_size != le64(program + 40) ||
                le64(program + 48) != ELF_AMD64_ADDRESS_SIZE ||
                (raw_offset | base) % ELF_AMD64_ADDRESS_SIZE)
                return SKR_ELF64_INVALID_FORMAT;
            *descriptor = program;
            break;
        }
        default:
            return SKR_ELF64_UNSUPPORTED;
        }
    }
    if (!image.segment_count) return SKR_ELF64_INVALID_FORMAT;
    if (!image.code_size) return SKR_ELF64_UNSUPPORTED;
    if (image.entry < image.code_start || image.entry - image.code_start >= image.code_size)
        return SKR_ELF64_INVALID_FORMAT;
    if (phdr && !find_file_mapping(&image, raw_offsets, program_offset,
                                   program_size, le64(phdr + 16)))
        return SKR_ELF64_INVALID_FORMAT;
    if (eh_frame) {
        SkrElf64Status status = validate_metadata_mapping(&image, raw_offsets, eh_frame,
                                                          SKR_ELF64_SEGMENT_EXECUTE);
        if (status != SKR_ELF64_OK) return status;
    }
    if (gnu_property) {
        SkrElf64Status status = validate_metadata_mapping(&image, raw_offsets, gnu_property, 0);
        if (status != SKR_ELF64_OK) return status;
        status = validate_gnu_property(file + (size_t)le64(gnu_property + 8),
                                       le64(gnu_property + 32));
        if (status != SKR_ELF64_OK) return status;
    }
    if (sframe) {
        SkrElf64Status status = validate_metadata_mapping(&image, raw_offsets, sframe, 0);
        if (status != SKR_ELF64_OK) return status;
        status = validate_sframe(file + (size_t)le64(sframe + 8), (size_t)le64(sframe + 32));
        if (status != SKR_ELF64_OK) return status;
    }
    if (relro) {
        SkrElf64Status status = apply_relro(&image, raw_offsets, relro);
        if (status != SKR_ELF64_OK) return status;
    }

    image.size = (size_t)(end - image.base);
    image.bytes = calloc(1, image.size);
    if (!image.bytes) return SKR_ELF64_NO_MEMORY;
    for (size_t i = 0; i < image.segment_count; ++i) {
        SkrElf64Segment *segment = &image.segments[i];
        segment->bytes = image.bytes + (size_t)(segment->base - image.base);
        if (segment->file_size)
            memcpy(segment->bytes, file + (size_t)raw_offsets[i], segment->file_size);
    }
    *out = image;
    return SKR_ELF64_OK;
}

void skr_elf64_free(SkrElf64Image *image) {
    if (!image) return;
    free(image->bytes);
    *image = (SkrElf64Image){0};
}

const char *skr_elf64_status_name(SkrElf64Status status) {
    switch (status) {
    case SKR_ELF64_OK: return "ok";
    case SKR_ELF64_INVALID_ARGUMENT: return "invalid argument";
    case SKR_ELF64_INVALID_FORMAT: return "invalid ELF image";
    case SKR_ELF64_UNSUPPORTED: return "unsupported ELF64 image";
    case SKR_ELF64_NO_MEMORY: return "out of memory";
    }
    return "unknown ELF64 status";
}
