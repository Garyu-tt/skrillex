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

static void check_port_matrix(void) {
    const uint32_t sentinel = UINT32_C(0x12345678);
    for (unsigned enabled = 0; enabled <= 1; ++enabled) {
        const uint32_t address = enabled ? UINT32_C(0x80000018) : UINT32_C(0x18);
        for (uint32_t port = 0; port <= UINT16_MAX; ++port) {
            for (unsigned width = 0; width <= 5; ++width) {
                for (unsigned write = 0; write <= 2; ++write) {
                    SkrX64EmptyPciConfig device = {.address = address};
                    uint32_t value = sentinel;
                    SkrMachineStatus expected = SKR_MACHINE_UNMAPPED;
                    uint32_t expected_value = sentinel, expected_address = address;
                    if (write == 2 || (width != 1 && width != 2 && width != 4)) {
                        expected = SKR_MACHINE_INVALID_ARGUMENT;
                    } else if (port == 0xcf8 && width == 4) {
                        expected = SKR_MACHINE_OK;
                        if (write) expected_address = UINT32_C(0x00345678);
                        else expected_value = address;
                    } else if (enabled && ((width == 1 && port >= 0xcfc && port <= 0xcff) ||
                               (width == 2 && (port == 0xcfc || port == 0xcfe)) ||
                               (width == 4 && port == 0xcfc))) {
                        expected = SKR_MACHINE_OK;
                        if (!write) expected_value = width == 1 ? 0xffu : width == 2 ? 0xffffu : UINT32_MAX;
                    }
                    assert(skr_x64_empty_pci_config_access(&device, (uint16_t)port,
                                                          width, write, &value) == expected);
                    assert(value == expected_value && device.address == expected_address);
                }
            }
        }
    }
}


static void check_address_bit_transitions(void) {
    SkrX64EmptyPciConfig device = {0};
    const uint32_t sentinel = UINT32_C(0x12345678);
    for (unsigned bit = 0; bit < 32; ++bit) {
        uint32_t one = UINT32_C(1) << bit;
        for (unsigned inverted = 0; inverted <= 1; ++inverted) {
            uint32_t input = inverted ? ~one : one;
            uint32_t expected = input & UINT32_C(0x80fffffc);
            uint32_t value = input;
            assert(skr_x64_empty_pci_config_access(&device, 0xcf8, 4, 1, &value) == SKR_MACHINE_OK);
            assert(value == input && device.address == expected);
            value = sentinel;
            assert(skr_x64_empty_pci_config_access(&device, 0xcf8, 4, 0, &value) == SKR_MACHINE_OK);
            assert(value == expected && device.address == expected);
            for (unsigned write = 0; write <= 1; ++write) {
                value = sentinel;
                int enabled = (input >> 31) != 0;
                assert(skr_x64_empty_pci_config_access(&device, 0xcfc, 4, write, &value) ==
                       (enabled ? SKR_MACHINE_OK : SKR_MACHINE_UNMAPPED));
                assert(value == (enabled && !write ? UINT32_MAX : sentinel));
                assert(device.address == expected);
            }
        }
    }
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
    check_port_matrix();
    check_address_bit_transitions();
    check_context_isolation();
    check_invalid_argument_matrix();
    puts("Empty legacy PCI mechanism 1 config: PASS");
    return 0;
}
