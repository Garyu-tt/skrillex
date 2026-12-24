/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/virtio_block.h"

#include <string.h>

enum {
    REQUEST_HEADER_BYTES = 16,
    REQUEST_IN = 0,
    REQUEST_OUT = 1,
    STATUS_OK = 0,
    STATUS_IOERR = 1,
    STATUS_UNSUPPORTED = 2
};

int skr_virtio_block_init(SkrVirtioBlock *device, const uint8_t *image, size_t size) {
    if (!device || !image || !size || size % SKR_VIRTIO_BLOCK_SECTOR_SIZE)
        return 0;
    *device = (SkrVirtioBlock){image, size};
    return 1;
}

uint64_t skr_virtio_block_capacity(const SkrVirtioBlock *device) {
    return device ? (uint64_t)(device->size / SKR_VIRTIO_BLOCK_SECTOR_SIZE) : 0;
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
        overlaps(current->writable, current->length, device->image, device->size))
        return 0;
    for (size_t other_index = 0; other_index < index; ++other_index) {
        const SkrVirtioSplitSegment *other = &segments[other_index];
        if (other->device_writable && other->length &&
            overlaps(current->writable, current->length, other->writable, other->length))
            return 0;
    }
    return 1;
}

static void copy_data(const uint8_t *source, size_t bytes,
                      const SkrVirtioSplitSegment *segments, size_t count) {
    for (size_t index = 0; bytes && index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (!segment->device_writable || !segment->length) continue;
        size_t length = segment->length < bytes ? segment->length : bytes;
        memcpy(segment->writable, source, length);
        source += length;
        bytes -= length;
    }
}

SkrVirtioSplitDisposition skr_virtio_block_request(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length) {
    const SkrVirtioBlock *device = context;
    uint64_t capacity = skr_virtio_block_capacity(device);
    if (!capacity || !device->image || !segments || !count ||
        count > SKR_VIRTIO_SPLIT_MAX_SIZE || !used_length)
        return SKR_VIRTIO_SPLIT_DEVICE_FAILED;

    uint8_t header[REQUEST_HEADER_BYTES];
    size_t copied = 0;
    uint64_t readable = 0;
    uint64_t writable = 0;
    uint8_t *status_byte = NULL;
    int seen_writable = 0;
    for (size_t index = 0; index < count; ++index) {
        const SkrVirtioSplitSegment *segment = &segments[index];
        if (segment->device_writable) seen_writable = 1;
        else if (seen_writable) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
        if (!segment->length) continue;
        if (segment->device_writable) {
            if (!writable_span_is_safe(device, segments, index))
                return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
            writable += segment->length;
            status_byte = segment->writable + segment->length - 1;
        } else {
            if (!segment->readable) return SKR_VIRTIO_SPLIT_DEVICE_FAILED;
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
        if (type == REQUEST_IN) {
            uint64_t bytes = writable - 1;
            uint64_t sectors = bytes / SKR_VIRTIO_BLOCK_SECTOR_SIZE;
            uint64_t sector = read_le(header + 8, 8);
            if (readable == sizeof header && sectors &&
                bytes % SKR_VIRTIO_BLOCK_SECTOR_SIZE == 0 && writable <= UINT32_MAX &&
                sector < capacity && sectors <= capacity - sector) {
                size_t offset = (size_t)(sector * SKR_VIRTIO_BLOCK_SECTOR_SIZE);
                copy_data(device->image + offset, (size_t)bytes, segments, count);
                status = STATUS_OK;
                *used_length = (uint32_t)writable;
            }
        } else if (type != REQUEST_OUT) {
            status = STATUS_UNSUPPORTED;
        }
    }
    *status_byte = status;
    return SKR_VIRTIO_SPLIT_COMPLETE;
}
