/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_VIRTIO_SPLIT_H
#define SKRILLEX_VIRTIO_SPLIT_H

#include "skrillex/machine.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_VIRTIO_SPLIT_MAX_SIZE 256u

typedef enum SkrVirtioSplitStatus {
    SKR_VIRTIO_SPLIT_OK = 0,
    SKR_VIRTIO_SPLIT_EMPTY,
    SKR_VIRTIO_SPLIT_RETRY,
    SKR_VIRTIO_SPLIT_INVALID_ARGUMENT,
    SKR_VIRTIO_SPLIT_INVALID_LAYOUT,
    SKR_VIRTIO_SPLIT_MEMORY_FAULT,
    SKR_VIRTIO_SPLIT_MALFORMED,
    SKR_VIRTIO_SPLIT_UNSUPPORTED,
    SKR_VIRTIO_SPLIT_DEVICE_ERROR
} SkrVirtioSplitStatus;

typedef struct SkrVirtioSplitLayout {
    uint64_t descriptors;
    uint64_t available;
    uint64_t used;
    uint16_t size;
} SkrVirtioSplitLayout;

typedef struct SkrVirtioSplitSegment {
    const uint8_t *readable;
    uint8_t *writable;
    uint32_t length;
    int device_writable;
} SkrVirtioSplitSegment;

typedef enum SkrVirtioSplitDisposition {
    SKR_VIRTIO_SPLIT_COMPLETE = 0,
    SKR_VIRTIO_SPLIT_BLOCKED,
    SKR_VIRTIO_SPLIT_DEVICE_FAILED
} SkrVirtioSplitDisposition;

/*
 * The callback borrows all segment pointers only for the call. For a nonempty
 * segment, only its permitted pointer is non-null. On COMPLETE, used_length is
 * the number of bytes initialized from the start of the writable segment
 * sequence. On BLOCKED or DEVICE_FAILED, the callback must leave guest memory
 * and device state unchanged. It must not reenter the queue or change mappings.
 */
typedef SkrVirtioSplitDisposition (*SkrVirtioSplitHandler)(
    void *context, const SkrVirtioSplitSegment *segments, size_t count,
    uint32_t *used_length);

typedef struct SkrVirtioSplit {
    const SkrMachine *machine;
    SkrVirtioSplitLayout layout;
    uint16_t completed;
} SkrVirtioSplit;

/*
 * Configure a modern little-endian direct split ring and initialize its used
 * header at index zero. Call only when enabling or resetting an idle queue.
 * The driver owns the descriptor and available areas. A transport owns feature
 * negotiation and must leave EVENT_IDX, INDIRECT_DESC, IN_ORDER and packed
 * rings disabled for this queue.
 *
 * Guest vCPUs, queue operations, and device callbacks must be serialized by the
 * caller. This synchronization orders guest publications before service and
 * device writes before the next guest access. The caller also owns CPU code
 * cache invalidation when a writable mapping is shared with translated code.
 */
SkrVirtioSplitStatus skr_virtio_split_init(SkrVirtioSplit *queue,
                                           const SkrMachine *machine,
                                           SkrVirtioSplitLayout layout);

/*
 * Attach a drained queue to restored guest RAM without clearing the used
 * header. The caller must stop the guest and all device callbacks, restore
 * the matching transport and device state, and supply layout and completed
 * from the same trusted checkpoint as the RAM. The 16-bit indices alone
 * cannot distinguish generations. Keep the queue object outside guest RAM.
 *
 * Requires the same direct split features and serialization as init, plus
 * read access to the used header. Both ring flags are preserved, including
 * any notification suppression. The caller owns polling and pending IRQs.
 * Returns RETRY if the available ring has pending work. A failure leaves
 * both the destination and guest memory untouched.
 */
SkrVirtioSplitStatus skr_virtio_split_rebind_idle(SkrVirtioSplit *queue,
                                                  const SkrMachine *machine,
                                                  SkrVirtioSplitLayout layout,
                                                  uint16_t completed);

/*
 * Service at most one available chain. The ring advances on successful
 * completion. interrupt_requested is optional and receives zero on every
 * other result. A transport may call again until EMPTY or RETRY.
 */
SkrVirtioSplitStatus skr_virtio_split_service(SkrVirtioSplit *queue,
                                              SkrVirtioSplitHandler handler,
                                              void *context,
                                              int *interrupt_requested);

#ifdef __cplusplus
}
#endif

#endif
