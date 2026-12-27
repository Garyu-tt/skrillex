/* SPDX-License-Identifier: GPL-3.0-or-later */
/* DRAFT, nothing implements it yet: the boundary between an ARM64 Linux kernel
 * and a translator image that the boot firmware put in reserved memory before
 * the kernel started. See docs/armada-isa-extension.md. */
#ifndef SKRILLEX_PLATFORM_ABI_H
#define SKRILLEX_PLATFORM_ABI_H

#include <stdint.h>

#define SKR_PLATFORM_DT_COMPATIBLE "skrillex,translator-v1"
#define SKR_PLATFORM_ABI_MAJOR 0u /* 0: may change without notice */
#define SKR_PLATFORM_ABI_MINOR 1u

/* What the image can execute; a bit is set only when its tests pass. */
#define SKR_CAP_GUEST_I386 (UINT64_C(1) << 0)
#define SKR_CAP_GUEST_X86_64 (UINT64_C(1) << 1)
#define SKR_CAP_GUEST_THREADS (UINT64_C(1) << 2)

/* At offset 0 of the reserved region, little endian. */
typedef struct SkrImageHeader {
    uint8_t magic[8]; /* "SKRXIMG\0" */
    uint16_t abi_major, abi_minor;
    uint32_t header_bytes;
    uint64_t image_bytes;   /* code and constants; position independent */
    uint64_t context_bytes; /* writable memory one guest thread needs */
    uint64_t guest_caps;    /* SKR_CAP_* */
    uint64_t host_hwcap;    /* AT_HWCAP bits the code requires */
    uint64_t entry_offset;  /* of the SkrEntryTable */
    uint8_t sha256[32];     /* of the image with this field zero */
} SkrImageHeader;

/* Why run() returned. The host handles it in ordinary Linux code. */
typedef enum SkrExit {
    SKR_EXIT_BUDGET = 1,
    SKR_EXIT_SYSCALL,
    SKR_EXIT_PAGE_FAULT, /* fault_address, fault_access */
    SKR_EXIT_UNDEFINED,  /* unimplemented or invalid instruction */
    SKR_EXIT_EXCEPTION,  /* vector: divide error, breakpoint, ... */
} SkrExit;

typedef struct SkrExitInfo {
    uint32_t reason; /* SkrExit */
    uint32_t vector;
    uint64_t fault_address;
    uint32_t fault_access, reserved;
    uint64_t retired;
} SkrExitInfo;

typedef struct SkrGuestRegs {
    uint64_t gpr[16]; /* RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8..R15 */
    uint64_t rip, rflags, fs_base, gs_base;
    uint32_t mxcsr, fcw;
    uint8_t xmm[16][16];
} SkrGuestRegs;

/* Plain calls in the caller's address space, no privilege change. The image
 * calls nothing back: code memory is handed to it at creation. */
typedef struct SkrEntryTable {
    int (*create)(void *context, void *code_write, void *code_exec,
                  uint64_t code_bytes);
    void (*destroy)(void *context);
    int (*run)(void *context, SkrGuestRegs *regs, uint64_t budget,
               SkrExitInfo *exit);
    void (*invalidate)(void *context, uint64_t guest_address, uint64_t bytes);
} SkrEntryTable;

/* /dev/skrillex: discovery and mapping only. */
typedef struct SkrDeviceCaps {
    uint32_t struct_bytes;
    uint16_t abi_major, abi_minor;
    uint64_t guest_caps, image_bytes, context_bytes;
} SkrDeviceCaps;
#define SKR_IOC_GET_CAPS 0x80205301u /* _IOR('S', 1, SkrDeviceCaps) */

#endif
