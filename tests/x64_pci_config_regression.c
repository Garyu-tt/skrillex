/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_pci_config.h"

#include <assert.h>
#include <stdio.h>

static void check_empty_bus(void) {
    static const struct {
        uint16_t port;
        unsigned width;
        uint32_t absent;
    } lanes[] = {
        {0x0cfc, 1, 0xff}, {0x0cfd, 1, 0xff}, {0x0cfe, 1, 0xff}, {0x0cff, 1, 0xff},
        {0x0cfc, 2, 0xffff}, {0x0cfe, 2, 0xffff},
        {0x0cfc, 4, UINT32_MAX}
    };
    const uint32_t sentinel = UINT32_C(0x12345678);
    SkrX64EmptyPciConfig device = {0};
    uint32_t value = sentinel;
    assert(skr_x64_empty_pci_config_access(&device, 0x0cf8, 4, 0, &value) ==
           SKR_MACHINE_OK);
    assert(value == 0);

    value = UINT32_MAX;
    assert(skr_x64_empty_pci_config_access(&device, 0x0cf8, 4, 1, &value) ==
           SKR_MACHINE_OK);
    assert(device.address == UINT32_C(0x80fffffc) && value == UINT32_MAX);
    value = sentinel;
    assert(skr_x64_empty_pci_config_access(&device, 0x0cf8, 4, 0, &value) ==
           SKR_MACHINE_OK);
    assert(value == UINT32_C(0x80fffffc));
    for (size_t lane = 0; lane < sizeof lanes / sizeof lanes[0]; ++lane) {
        value = sentinel;
        assert(skr_x64_empty_pci_config_access(&device, lanes[lane].port,
                                              lanes[lane].width, 0, &value) ==
               SKR_MACHINE_OK);
        assert(value == lanes[lane].absent);
        value = sentinel;
        assert(skr_x64_empty_pci_config_access(&device, lanes[lane].port,
                                              lanes[lane].width, 1, &value) ==
               SKR_MACHINE_OK);
        assert(value == sentinel && device.address == UINT32_C(0x80fffffc));
    }

    value = UINT32_C(0x7f123457);
    assert(skr_x64_empty_pci_config_access(&device, 0x0cf8, 4, 1, &value) ==
           SKR_MACHINE_OK);
    assert(device.address == UINT32_C(0x00123454));
    for (size_t lane = 0; lane < sizeof lanes / sizeof lanes[0]; ++lane) {
        for (unsigned write = 0; write <= 1; ++write) {
            value = sentinel;
            assert(skr_x64_empty_pci_config_access(&device, lanes[lane].port,
                                                  lanes[lane].width, write, &value) ==
                   SKR_MACHINE_UNMAPPED);
            assert(value == sentinel && device.address == UINT32_C(0x00123454));
        }
    }
}

static void check_rejected_shapes(void) {
    static const struct {
        uint16_t port;
        unsigned width;
    } shapes[] = {
        {0x0cf7, 4}, {0x0cf8, 1}, {0x0cf8, 2}, {0x0cf9, 1}, {0x0cfa, 2},
        {0x0cfb, 1}, {0x0cfd, 2}, {0x0cfe, 4}, {0x0cff, 2}, {0x0d00, 1}
    };
    const uint32_t address = UINT32_C(0x80000018);
    const uint32_t sentinel = UINT32_C(0x12345678);
    SkrX64EmptyPciConfig device = {.address = address};
    uint32_t value = sentinel;
    for (size_t shape = 0; shape < sizeof shapes / sizeof shapes[0]; ++shape) {
        for (unsigned write = 0; write <= 1; ++write) {
            assert(skr_x64_empty_pci_config_access(&device, shapes[shape].port,
                                                  shapes[shape].width, write, &value) ==
                   SKR_MACHINE_UNMAPPED);
            assert(value == sentinel && device.address == address);
        }
    }
    assert(skr_x64_empty_pci_config_access(NULL, 0x0cfc, 4, 0, &value) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_x64_empty_pci_config_access(&device, 0x0cfc, 4, 0, NULL) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_x64_empty_pci_config_access(&device, 0x0cf8, 3, 1, &value) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(skr_x64_empty_pci_config_access(&device, 0x0cf8, 4, 2, &value) ==
           SKR_MACHINE_INVALID_ARGUMENT);
    assert(value == sentinel && device.address == address);
}

/* Rejected API shapes must not mutate the latch or caller's value, even
 * on an otherwise valid address/data port. */
static void check_invalid_argument_matrix(void) {
    static const unsigned widths[] = {0, 1, 2, 3, 4, 5, 8, 255, UINT32_MAX};
    static const unsigned directions[] = {0, 1, 2, 3, 255, UINT32_MAX};
    static const uint16_t ports[] = {0x0cf8, 0x0cfc, 0x0cfd, 0xffff};
    const uint32_t sentinel = UINT32_C(0x5a123456);
    for (unsigned enabled = 0; enabled < 2; ++enabled) {
        const uint32_t address = UINT32_C(0x00123454) | ((uint32_t)enabled << 31);
        for (size_t p = 0; p < sizeof ports / sizeof ports[0]; ++p) {
            for (size_t w = 0; w < sizeof widths / sizeof widths[0]; ++w) {
                for (size_t d = 0; d < sizeof directions / sizeof directions[0]; ++d) {
                    const unsigned width = widths[w], write = directions[d];
                    for (unsigned nulls = 0; nulls < 4; ++nulls) {
                        if (!nulls && (width == 1 || width == 2 || width == 4) && write <= 1)
                            continue;
                        SkrX64EmptyPciConfig device = {.address = address};
                        uint32_t value = sentinel;
                        assert(skr_x64_empty_pci_config_access(nulls & 1 ? NULL : &device,
                               ports[p], width, write, nulls & 2 ? NULL : &value) ==
                               SKR_MACHINE_INVALID_ARGUMENT);
                        assert(device.address == address && value == sentinel);
                    }
                }
            }
        }
    }
}

int main(void) {
    check_empty_bus();
    check_rejected_shapes();
    check_invalid_argument_matrix();
    puts("Empty legacy PCI mechanism 1 config: PASS");
    return 0;
}
