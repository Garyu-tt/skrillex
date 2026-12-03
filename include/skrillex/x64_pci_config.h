/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_X64_PCI_CONFIG_H
#define SKRILLEX_X64_PCI_CONFIG_H

#include "skrillex/machine.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Zero-initialize for an empty, disabled PCI configuration mechanism 1. */
typedef struct SkrX64EmptyPciConfig {
    uint32_t address;
} SkrX64EmptyPciConfig;

/*
 * Claim only dword CF8 address accesses and naturally aligned 1/2/4-byte
 * CFC-CFF data accesses while the enable bit is set. There are no functions:
 * selected reads return all ones within width and selected writes are ignored.
 * Unclaimed port cycles return SKR_MACHINE_UNMAPPED. Rejection preserves
 * both device state and value. Synchronize shared device state externally.
 */
SkrMachineStatus skr_x64_empty_pci_config_access(void *context, uint16_t port,
                                                   unsigned width, unsigned write,
                                                   uint32_t *value);

#ifdef __cplusplus
}
#endif

#endif
