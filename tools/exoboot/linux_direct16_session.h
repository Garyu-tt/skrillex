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


/* Caller owns all views. The execution core never turns a mailbox-supplied
 * physical address into a pointer. */
unsigned ld16_run_guest(uintptr_t runtime, const SkrLinuxDirect16Inputs *inputs,
                        const SkrLinuxDirect16BackingView *views, size_t count,
                        Console *console, SkrLinuxDirect16Report *report);
#endif
