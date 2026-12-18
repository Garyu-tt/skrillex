/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_block.h"

#include <string.h>

enum {
    REQUEST_HEADER_BYTES = 16,
    REQUEST_IN = 0,
    REQUEST_OUT = 1,
    REQUEST_FLUSH = 4,
    STATUS_OK = 0,
    STATUS_IOERR = 1,
    STATUS_UNSUPPORTED = 2
};

int skr_virtio_block_init(SkrVirtioBlock *device, const uint8_t *image, size_t size) {
    if (!device || !image || !size || size % SKR_VIRTIO_BLOCK_SECTOR_SIZE)
        return 0;
    *device = (SkrVirtioBlock){.image = image, .size = size};
    return 1;
}

int skr_virtio_block_init_io(SkrVirtioBlock *device, SkrVirtioBlockIo io, uint64_t size) {
    if (!device || !io.read || !size || size % SKR_VIRTIO_BLOCK_SECTOR_SIZE ||
        !!io.write != !!io.flush)
        return 0;
    *device = (SkrVirtioBlock){.size = size, .io = io};
    return 1;
}

uint64_t skr_virtio_block_capacity(const SkrVirtioBlock *device) {
    return device ? (uint64_t)(device->size / SKR_VIRTIO_BLOCK_SECTOR_SIZE) : 0;
}

uint64_t skr_virtio_block_features(const SkrVirtioBlock *device) {
    return device && !device->image && device->io.write && device->io.flush
        ? SKR_VIRTIO_BLOCK_F_FLUSH : SKR_VIRTIO_BLOCK_F_RO;
}

static uint64_t read_le(const uint8_t *bytes, unsigned size) {
    uint64_t value = 0;
    for (unsigned index = 0; index < size; ++index)
        value |= (uint64_t)bytes[index] << (8 * index);
    return value;
}

static int overlaps(const uint8_t *first, size_t first_size,
                    const uint8_t *second, size_t second_size) {
    uintptr_t left = (uintptr_t)first;
    uintptr_t right = (uintptr_t)second;
    return left < right ? right - left < first_size
                        : left - right < second_size;
}

static int writable_span_is_safe(const SkrVirtioBlock *device,
                                  const SkrVirtioSplitSegment *segments,
                                  size_t index) {
    const SkrVirtioSplitSegment *current = &segments[index];
    if (!current->writable ||
        overlaps(current->writable, current->length, (const uint8_t *)device, sizeof *device) ||
        (device->image &&
        overlaps(current->writable, current->length, device->image, (size_t)device->size)))
        return 0;
    for (size_t other_index = 0; other_index < index; ++other_index) {
        const SkrVirtioSplitSegment *other = &segments[other_index];
        if (other->device_writable && other->length &&
            overlaps(current->writable, current->length, other->writable, other->length))
            return 0;
    }
    return 1;
}

static int transfer(const SkrVirtioBlock *device, uint64_t offset, uint64_t bytes,
                    const SkrVirtioSplitSegment *segments, size_t count,
                    int write, uint32_t *used_length) {
    size_t skip = write ? REQUEST_HEADER_BYTES : 0;
    for (size_t index = 0; bytes && index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (!!segment->device_writable == write || !segment->length) continue;
        if (skip >= segment->length) {
            skip -= segment->length;
            continue;
        }
        size_t length = segment->length - skip;
        if (length > bytes) length = (size_t)bytes;
        if (write) {
            if (device->io.write(device->io.context, offset, segment->readable + skip,
                                 length) != length) return 0;
        } else if (device->image) {
            memcpy(segment->writable, device->image + (size_t)offset, length);
        } else {
            size_t initialized = device->io.read(device->io.context, offset,
                                                 segment->writable, length);
            if (initialized > length) return 0;
            *used_length += (uint32_t)initialized;
            if (initialized != length) return 0;
        }
        skip = 0;
        offset += length;
        bytes -= length;
    }
    return !bytes;
}

static SkrVirtioSplitDisposition request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length, int writeback) {
    const SkrVirtioBlock *device = context;
    uint64_t capacity = skr_virtio_block_capacity(device);
    if (!capacity || (!device->image && !device->io.read) || !segments || !count ||
        count > SKR_VIRTIO_SPLIT_MAX_SIZE || !used_length)
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;

    uint8_t header[REQUEST_HEADER_BYTES];
    size_t copied = 0;
    uint64_t readable = 0;
    uint64_t writable = 0;
    uint8_t *status_byte = NULL;
    for (size_t index = 0; index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (!segment->length) continue;
        if (segment->device_writable) {
            if (!writable_span_is_safe(device, segments, index))
                return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
            writable += segment->length;
            status_byte = segment->writable + segment->length - 1;
        } else {
            if (!segment->readable || writable) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
            readable += segment->length;
            size_t chunk = sizeof header - copied;
            if (segment->length < chunk) chunk = segment->length;
            if (chunk) memcpy(header + copied, segment->readable, chunk);
            copied += chunk;
        }
    }
    if (!status_byte) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;

    uint8_t status = STATUS_IOERR;
    *used_length = writable == 1 ? 1 : 0;
    if (copied == sizeof header) {
        uint64_t type = read_le(header, 4);
        int writable_media = !(skr_virtio_block_features(device) & SKR_VIRTIO_BLOCK_F_RO);
        if (type == REQUEST_IN || type == REQUEST_OUT) {
            int write = type == REQUEST_OUT;
            uint64_t bytes = write ? readable - sizeof header : writable - 1;
            uint64_t sectors = bytes / SKR_VIRTIO_BLOCK_SECTOR_SIZE;
            uint64_t sector = read_le(header + 8, 8);
            int valid = write ? writable_media && writable == 1 : readable == sizeof header;
            if (valid && sectors &&
                bytes % SKR_VIRTIO_BLOCK_SECTOR_SIZE == 0 && writable <= UINT32_MAX &&
                sector < capacity && sectors <= capacity - sector &&
                transfer(device, sector * SKR_VIRTIO_BLOCK_SECTOR_SIZE, bytes,
                         segments, count, write, used_length) &&
                (!write || writeback || device->io.flush(device->io.context))) {
                status = STATUS_OK;
                *used_length = (uint32_t)writable;
            }
        } else if (type == REQUEST_FLUSH && writable_media && writeback) {
            if (readable == sizeof header && writable == 1 &&
                read_le(header + 8, 8) == 0 && device->io.flush(device->io.context))
                status = STATUS_OK;
        } else {
            status = STATUS_UNSUPPORTED;
        }
    }
    *status_byte = status;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}

SkrVirtioSplitDisposition skr_virtio_block_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    return request(context, segments, count, used_length, 0);
}

SkrVirtioSplitDisposition skr_virtio_block_request_writeback(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    return request(context, segments, count, used_length, 1);
}
