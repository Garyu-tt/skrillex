/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LINUX_REPLAY_NET_H
#define SKR_LINUX_REPLAY_NET_H

#include "skrillex/virtio_net.h"
#include "skrillex/x64_pic8259.h"

#define REPLAY_NET_BASE UINT64_C(0xf0002000)
#define REPLAY_NET_IRQ 7u
#define REPLAY_NET_CMDLINE " virtio_mmio.device=512@0xf0002000:7"

typedef struct ReplayNet {
    SkrVirtioNet device;
    SkrVirtioMmio transport;
    SkrX64Pic8259 *pic;
    void *backend;
    uint64_t host_rx_dropped, guest_errors, polls;
} ReplayNet;

/* Optional hosted adapter, linked only by the explicit net-user targets.
 * Uses the existing native host sockets through libslirp. No port forwards,
 * host commands, TFTP files or guest pointers are retained. Initialize to zero
 * and serialize attach/poll/guest execution/close on one caller-owned thread.
 * Native library calls contain newly generated SIGPIPE on that Linux thread;
 * the caller's signal dispositions/mask and earlier pending signal survive. */
int replay_net_attach(ReplayNet *net, SkrMachine *machine, SkrX64Pic8259 *pic);
/* Nonblocking while the CPU runs; an idle call may wait at most 10 ms. */
int replay_net_poll(ReplayNet *net, unsigned maximum_wait_ms);
int replay_net_service(void *context, int may_wait);
void replay_net_close(ReplayNet *net);
const char *replay_net_version(void);

#endif
