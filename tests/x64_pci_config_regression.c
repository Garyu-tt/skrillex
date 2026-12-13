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

/* Independent guest contexts must never share the configuration latch. */
static void check_context_isolation(void) {
    SkrX64EmptyPciConfig devices[2] = {{0}, {0}};
    uint32_t expected[2] = {0, 0};
    const uint32_t sentinel = UINT32_C(0x12345678);
    for (unsigned bit = 0; bit < 32; ++bit) {
        for (unsigned selected = 0; selected < 2; ++selected) {
            for (unsigned enabled = 0; enabled < 2; ++enabled) {
                uint32_t value = (UINT32_C(1) << bit) | (enabled ? UINT32_C(0x80000000) : 0);
                const uint32_t input = value;
                /* Independently encode enable, bus/device/function and register fields. */
                expected[selected] = (input & UINT32_C(0x80000000)) |
                                     (((input >> 2) & UINT32_C(0x003fffff)) << 2);
                assert(skr_x64_empty_pci_config_access(&devices[selected], 0xcf8, 4, 1, &value) == SKR_MACHINE_OK);
                assert(value == input);
                for (unsigned guest = 0; guest < 2; ++guest) {
                    value = sentinel;
                    assert(skr_x64_empty_pci_config_access(&devices[guest], 0xcf8, 4, 0, &value) == SKR_MACHINE_OK);
                    assert(value == expected[guest]);
                    for (unsigned write = 0; write < 2; ++write) {
                        value = sentinel;
                        const int active = (expected[guest] >> 31) != 0;
                        assert(skr_x64_empty_pci_config_access(&devices[guest], 0xcfc, 4, write, &value) ==
                               (active ? SKR_MACHINE_OK : SKR_MACHINE_UNMAPPED));
                        assert(value == (active && !write ? UINT32_MAX : sentinel));
                        assert(devices[0].address == expected[0] && devices[1].address == expected[1]);
                    }
                }
            }
        }
    }
}

int main(void) {
    check_empty_bus();
    check_rejected_shapes();
    check_context_isolation();
    puts("Empty legacy PCI mechanism 1 config: PASS");
    return 0;
}
