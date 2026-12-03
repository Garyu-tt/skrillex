/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_pci_config.h"

#define CONFIG_ADDRESS_PORT 0x0cf8u
#define CONFIG_DATA_PORT    0x0cfcu
#define CONFIG_ENABLE_BIT   UINT32_C(0x80000000)
#define CONFIG_ADDRESS_MASK UINT32_C(0x80fffffc)

SkrMachineStatus skr_x64_empty_pci_config_access(void *context, uint16_t port,
                                                   unsigned width, unsigned write,
                                                   uint32_t *value) {
    if (!context || !value || (width != 1 && width != 2 && width != 4) || write > 1)
        return SKR_MACHINE_INVALID_ARGUMENT;
    SkrX64EmptyPciConfig *device = context;
    if (port == CONFIG_ADDRESS_PORT && width == 4) {
        if (write) device->address = *value & CONFIG_ADDRESS_MASK;
        else *value = device->address & CONFIG_ADDRESS_MASK;
        return SKR_MACHINE_OK;
    }

    if (port < CONFIG_DATA_PORT || !(device->address & CONFIG_ENABLE_BIT))
        return SKR_MACHINE_UNMAPPED;
    unsigned lane = port - CONFIG_DATA_PORT;
    if (lane > 4u - width || (lane & (width - 1u)))
        return SKR_MACHINE_UNMAPPED;

    if (!write) *value = UINT32_MAX >> (32u - width * 8u);
    return SKR_MACHINE_OK;
}
