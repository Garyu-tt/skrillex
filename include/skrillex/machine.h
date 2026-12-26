/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SKRILLEX_MACHINE_H
#define SKRILLEX_MACHINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SKR_MACHINE_MAX_REGIONS 32u

typedef enum SkrMachinePermission {
    SKR_MACHINE_READ = 1u << 0,
    SKR_MACHINE_WRITE = 1u << 1,
    SKR_MACHINE_EXECUTE = 1u << 2
} SkrMachinePermission;

typedef enum SkrMachineStatus {
    SKR_MACHINE_OK = 0,
    SKR_MACHINE_INVALID_ARGUMENT,
    SKR_MACHINE_RANGE,
    SKR_MACHINE_OVERLAP,
    SKR_MACHINE_FULL,
    SKR_MACHINE_UNMAPPED,
    SKR_MACHINE_PERMISSION,
    SKR_MACHINE_NOT_RAM,
    SKR_MACHINE_DEVICE_FAULT
} SkrMachineStatus;

/*
 * Callbacks receive one fully checked transaction with a region-relative
 * offset. Bytes are in ascending physical address order. Nonzero signals
 * success. A rejected access must have no device side effects and a rejected
 * read must leave the output unchanged. Callbacks own their device state and
 * may not modify the mapping table during dispatch.
 */
typedef int (*SkrMachineMmioRead)(void *context, uint64_t offset,
                                 uint8_t *bytes, size_t size);
typedef int (*SkrMachineMmioWrite)(void *context, uint64_t offset,
                                  const uint8_t *bytes, size_t size);

typedef struct SkrMachineRegion {
    uint64_t base;
    uint64_t last;
    unsigned permissions;
    uint8_t *ram;
    SkrMachineMmioRead read;
    SkrMachineMmioWrite write;
    void *context;
} SkrMachineRegion;

/*
 * Zero-initialize and modify only through the mapping functions. All addresses
 * refer to physical bytes. The caller owns backing RAM and device contexts
 * for the lifetime of the mapping. Synchronize concurrent access externally.
 */
typedef struct SkrMachine {
    SkrMachineRegion regions[SKR_MACHINE_MAX_REGIONS];
    size_t region_count;
#ifdef SKR_X64_VCPU_THREADS
    /* Serializes MMIO between vCPU threads: enter is 1 before a device
     * callback and 0 after it. NULL leaves MMIO unguarded. */
    void (*mmio_guard)(void *context, int enter);
    void *mmio_guard_context;
#endif
} SkrMachine;

SkrMachineStatus skr_machine_map_ram(SkrMachine *machine, uint64_t base,
                                     uint8_t *bytes, size_t size,
                                     unsigned permissions);
SkrMachineStatus skr_machine_map_mmio(SkrMachine *machine, uint64_t base,
                                      size_t size, unsigned permissions,
                                      void *context, SkrMachineMmioRead read,
                                      SkrMachineMmioWrite write);

/*
 * Each nonempty span must fit wholly in one region and satisfy all requested
 * permissions. Spans never invoke MMIO. The caller retains responsibility
 * for the returned pointer's lifetime, synchronization and allowed access.
 */
SkrMachineStatus skr_machine_ram_span(const SkrMachine *machine,
                                      uint64_t address, size_t size,
                                      unsigned permissions,
                                      const uint8_t **bytes);
SkrMachineStatus skr_machine_ram_write_span(const SkrMachine *machine,
                                            uint64_t address, size_t size,
                                            uint8_t **bytes);

SkrMachineStatus skr_machine_read(const SkrMachine *machine, uint64_t address,
                                  void *bytes, size_t size);
SkrMachineStatus skr_machine_write(const SkrMachine *machine, uint64_t address,
                                   const void *bytes, size_t size);
SkrMachineStatus skr_machine_fetch(const SkrMachine *machine, uint64_t address,
                                   void *bytes, size_t size);

/* Access 1, 2, 4 or 8 little-endian bytes. Writes take the low bits of value. */
SkrMachineStatus skr_machine_read_le(const SkrMachine *machine, uint64_t address,
                                     unsigned width, uint64_t *value);
SkrMachineStatus skr_machine_write_le(const SkrMachine *machine, uint64_t address,
                                      unsigned width, uint64_t value);
const char *skr_machine_status_name(SkrMachineStatus status);

#ifdef __cplusplus
}
#endif

#endif
