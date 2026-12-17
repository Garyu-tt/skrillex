/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_LD16_SESSION_H
#define SKR_LD16_SESSION_H
#include "skrillex/linux_direct16.h"
enum {
    STATE = 336, CURRENT_EL = 337, MMU_STATUS = 345, LAYOUT_STATUS,
    GUEST_STATUS, RETIRED, CALLS = 350, RIP = 352, OPCODE = 354, PORT,
    TX_LENGTH, TX_CRC, STACK_USED, GUARD_OK, MEMORY, ACCOUNTING = 362,
    MIDR = 363, CPUECTLR = 365, TX_OVERFLOW = 367,
    READY = 2, RUNNING, TERMINAL, BAD_INPUT = 0x102, BAD_MMU, BAD_LAYOUT,
    BAD_GUEST, BAD_STACK, BAD_REPORT,
    SERIAL_OFFSET = 0x600, RING = SKR_LINUX_DIRECT16_MAILBOX_BYTES - SERIAL_OFFSET,
    STACK_START = 0x100000, GUARD_END = 0x101000, STACK_TOP = 0x1f0000
};
_Static_assert((int)STATE == (int)SKR_LINUX_DIRECT16_TELEMETRY_WORD &&
               TX_OVERFLOW + 1 == SKR_LINUX_DIRECT16_STOP_WORD &&
               SERIAL_OFFSET >= SKR_LINUX_DIRECT16_SNAPSHOT_WORDS * 4,
               "assembly, ABI2 telemetry and serial storage must not overlap");

typedef struct {
    volatile uint32_t *words;
    uint8_t *serial;
} Console;

#ifndef SKR_LINUX_DIRECT16_VIRT
/* Trusted caller data, independent of the ABI2 page and its lease digest.
 * The owner must keep the manifest and staged bytes immutable throughout
 * verification and population. Each digest is in standard SHA-256 byte order. */
typedef struct Ld16InputManifest {
    uint8_t kernel[32];
    uint8_t initramfs[32];
} Ld16InputManifest;

unsigned ld16_run_guest_verified(uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
                                 const SkrLinuxDirect16BackingView *views, size_t count,
                                 Console *console, SkrLinuxDirect16Report *report,
                                 const Ld16InputManifest *manifest);
#endif

/* The optional provider is supplied by the platform. The virt image has
 * no storage owner and must keep rejecting storage service descriptors. */
#ifdef SKR_LINUX_DIRECT16_STORAGE
#ifdef SKR_LINUX_DIRECT16_VIRT
#error "The virt launcher has no LD16 storage owner"
#endif
#include "linux_direct16_storage.h"
unsigned ld16_run_guest_storage(uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
                                const SkrLinuxDirect16BackingView *views, size_t count,
                                Console *console, SkrLinuxDirect16Report *report,
                                SkrLd16Storage *storage);
#endif

/* Caller owns all views. The execution core never turns a mailbox-supplied
 * physical address into a pointer. */
unsigned ld16_run_guest(uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
                        const SkrLinuxDirect16BackingView *views, size_t count,
                        Console *console, SkrLinuxDirect16Report *report);
#endif
