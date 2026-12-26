/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "skrillex/machine.h"

#include <string.h>

#define MACHINE_ALL_PERMISSIONS \
    ((unsigned)(SKR_MACHINE_READ | SKR_MACHINE_WRITE | SKR_MACHINE_EXECUTE))

static SkrMachineStatus range_last(uint64_t address, size_t size,
                                   uint64_t *last) {
    if (!size) return SKR_MACHINE_INVALID_ARGUMENT;
    if (size - 1 > UINT64_MAX - address) return SKR_MACHINE_RANGE;
    *last = address + (uint64_t)(size - 1);
    return SKR_MACHINE_OK;
}

static int valid_permissions(unsigned permissions) {
    return permissions && !(permissions & ~MACHINE_ALL_PERMISSIONS);
}

static int valid_machine(const SkrMachine *machine) {
    return machine && machine->region_count <= SKR_MACHINE_MAX_REGIONS;
}

static SkrMachineStatus map_region(SkrMachine *machine, SkrMachineRegion region,
                                   size_t size) {
    if (!valid_machine(machine) || !valid_permissions(region.permissions))
        return SKR_MACHINE_INVALID_ARGUMENT;
    SkrMachineStatus status = range_last(region.base, size, &region.last);
    if (status != SKR_MACHINE_OK) return status;

    for (size_t i = 0; i < machine->region_count; ++i) {
        const SkrMachineRegion *other = &machine->regions[i];
        if (region.base <= other->last && other->base <= region.last)
            return SKR_MACHINE_OVERLAP;
    }
    if (machine->region_count == SKR_MACHINE_MAX_REGIONS)
        return SKR_MACHINE_FULL;
    machine->regions[machine->region_count++] = region;
    return SKR_MACHINE_OK;
}

SkrMachineStatus skr_machine_map_ram(SkrMachine *machine, uint64_t base,
                                     uint8_t *bytes, size_t size,
                                     unsigned permissions) {
    if (!bytes) return SKR_MACHINE_INVALID_ARGUMENT;
    const SkrMachineRegion region = {
        .base = base,
        .permissions = permissions,
        .ram = bytes
    };
    return map_region(machine, region, size);
}

SkrMachineStatus skr_machine_map_mmio(SkrMachine *machine, uint64_t base,
                                      size_t size, unsigned permissions,
                                      void *context, SkrMachineMmioRead read,
                                      SkrMachineMmioWrite write) {
    if ((permissions & SKR_MACHINE_EXECUTE) ||
        ((permissions & SKR_MACHINE_READ) && !read) ||
        ((permissions & SKR_MACHINE_WRITE) && !write))
        return SKR_MACHINE_INVALID_ARGUMENT;
    const SkrMachineRegion region = {
        .base = base,
        .permissions = permissions,
        .read = read,
        .write = write,
        .context = context
    };
    return map_region(machine, region, size);
}

static SkrMachineStatus find_region(const SkrMachine *machine, uint64_t address,
                                    size_t size, unsigned permissions,
                                    const SkrMachineRegion **region) {
    if (!valid_machine(machine) || !valid_permissions(permissions))
        return SKR_MACHINE_INVALID_ARGUMENT;
    uint64_t last;
    SkrMachineStatus status = range_last(address, size, &last);
    if (status != SKR_MACHINE_OK) return status;

    for (size_t i = 0; i < machine->region_count; ++i) {
        const SkrMachineRegion *mapped = &machine->regions[i];
        if (address < mapped->base || address > mapped->last) continue;
        if (last > mapped->last) return SKR_MACHINE_RANGE;
        if ((mapped->permissions & permissions) != permissions)
            return SKR_MACHINE_PERMISSION;
        *region = mapped;
        return SKR_MACHINE_OK;
    }
    return SKR_MACHINE_UNMAPPED;
}

static SkrMachineStatus find_ram(const SkrMachine *machine, uint64_t address,
                                 size_t size, unsigned permissions,
                                 uint8_t **bytes) {
    *bytes = NULL;
    const SkrMachineRegion *region;
    SkrMachineStatus status = find_region(machine, address, size, permissions,
                                          &region);
    if (status != SKR_MACHINE_OK) return status;
    if (!region->ram) return SKR_MACHINE_NOT_RAM;
    *bytes = region->ram + (size_t)(address - region->base);
    return SKR_MACHINE_OK;
}

SkrMachineStatus skr_machine_ram_span(const SkrMachine *machine,
                                      uint64_t address, size_t size,
                                      unsigned permissions,
                                      const uint8_t **bytes) {
    if (!bytes) return SKR_MACHINE_INVALID_ARGUMENT;
    uint8_t *ram;
    SkrMachineStatus status = find_ram(machine, address, size, permissions, &ram);
    *bytes = ram;
    return status;
}

SkrMachineStatus skr_machine_ram_write_span(const SkrMachine *machine,
                                            uint64_t address, size_t size,
                                            uint8_t **bytes) {
    if (!bytes) return SKR_MACHINE_INVALID_ARGUMENT;
    return find_ram(machine, address, size, SKR_MACHINE_WRITE, bytes);
}

static void guard_mmio(const SkrMachine *machine, int enter) {
#ifdef SKR_X64_VCPU_THREADS
    if (machine->mmio_guard) machine->mmio_guard(machine->mmio_guard_context, enter);
#else
    (void)machine;
    (void)enter;
#endif
}

SkrMachineStatus skr_machine_read(const SkrMachine *machine, uint64_t address,
                                  void *bytes, size_t size) {
    if (!bytes) return SKR_MACHINE_INVALID_ARGUMENT;
    const SkrMachineRegion *region;
    SkrMachineStatus status = find_region(machine, address, size, SKR_MACHINE_READ,
                                          &region);
    if (status != SKR_MACHINE_OK) return status;

    uint64_t offset = address - region->base;
    if (!region->ram) {
        guard_mmio(machine, 1);
        const int accepted = region->read(region->context, offset, bytes, size);
        guard_mmio(machine, 0);
        return accepted ? SKR_MACHINE_OK : SKR_MACHINE_DEVICE_FAULT;
    }
    memmove(bytes, region->ram + (size_t)offset, size);
    return SKR_MACHINE_OK;
}

SkrMachineStatus skr_machine_write(const SkrMachine *machine, uint64_t address,
                                   const void *bytes, size_t size) {
    if (!bytes) return SKR_MACHINE_INVALID_ARGUMENT;
    const SkrMachineRegion *region;
    SkrMachineStatus status = find_region(machine, address, size, SKR_MACHINE_WRITE,
                                          &region);
    if (status != SKR_MACHINE_OK) return status;

    uint64_t offset = address - region->base;
    if (!region->ram) {
        guard_mmio(machine, 1);
        const int accepted = region->write(region->context, offset, bytes, size);
        guard_mmio(machine, 0);
        return accepted ? SKR_MACHINE_OK : SKR_MACHINE_DEVICE_FAULT;
    }
    memmove(region->ram + (size_t)offset, bytes, size);
    return SKR_MACHINE_OK;
}

SkrMachineStatus skr_machine_fetch(const SkrMachine *machine, uint64_t address,
                                   void *bytes, size_t size) {
    if (!bytes) return SKR_MACHINE_INVALID_ARGUMENT;
    const uint8_t *ram;
    SkrMachineStatus status = skr_machine_ram_span(machine, address, size,
                                                   SKR_MACHINE_EXECUTE, &ram);
    if (status == SKR_MACHINE_OK) memmove(bytes, ram, size);
    return status;
}

static int scalar_width(unsigned width) {
    return width == 1 || width == 2 || width == 4 || width == 8;
}

SkrMachineStatus skr_machine_read_le(const SkrMachine *machine, uint64_t address,
                                     unsigned width, uint64_t *value) {
    if (!value || !scalar_width(width)) return SKR_MACHINE_INVALID_ARGUMENT;
    uint8_t bytes[8];
    SkrMachineStatus status = skr_machine_read(machine, address, bytes, width);
    if (status != SKR_MACHINE_OK) return status;

    uint64_t result = 0;
    for (unsigned i = 0; i < width; ++i)
        result |= (uint64_t)bytes[i] << (8 * i);
    *value = result;
    return SKR_MACHINE_OK;
}

SkrMachineStatus skr_machine_write_le(const SkrMachine *machine, uint64_t address,
                                      unsigned width, uint64_t value) {
    if (!scalar_width(width)) return SKR_MACHINE_INVALID_ARGUMENT;
    uint8_t bytes[8];
    for (unsigned i = 0; i < width; ++i)
        bytes[i] = (uint8_t)(value >> (8 * i));
    return skr_machine_write(machine, address, bytes, width);
}

const char *skr_machine_status_name(SkrMachineStatus status) {
    switch (status) {
        case SKR_MACHINE_OK: return "ok";
        case SKR_MACHINE_INVALID_ARGUMENT: return "invalid argument";
        case SKR_MACHINE_RANGE: return "invalid physical range";
        case SKR_MACHINE_OVERLAP: return "overlapping physical mapping";
        case SKR_MACHINE_FULL: return "physical mapping table full";
        case SKR_MACHINE_UNMAPPED: return "unmapped physical address";
        case SKR_MACHINE_PERMISSION: return "physical access denied";
        case SKR_MACHINE_NOT_RAM: return "physical range is not RAM";
        case SKR_MACHINE_DEVICE_FAULT: return "MMIO device rejected access";
        default: return "unknown machine status";
    }
}
