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

static void check_latch_isolation(void) {
    SkrX64EmptyPciConfig a = {0}, b = {0};
    for (unsigned bit = 0; bit < 32; ++bit) {
        const uint32_t one = UINT32_C(1) << bit;
        const uint32_t expected = (bit == 31 || (bit >= 2 && bit <= 23)) ? one : 0;
        uint32_t value = UINT32_C(0x80001234);
        assert(skr_x64_empty_pci_config_access(&b, 0xcf8, 4, 1, &value) == SKR_MACHINE_OK);
        value = one;
        assert(skr_x64_empty_pci_config_access(&a, 0xcf8, 4, 1, &value) == SKR_MACHINE_OK);
        assert(value == one && a.address == expected);
        value = UINT32_MAX;
        assert(skr_x64_empty_pci_config_access(&a, 0xcf8, 4, 0, &value) == SKR_MACHINE_OK);
        assert(value == expected);
        assert(skr_x64_empty_pci_config_access(&b, 0xcf8, 4, 0, &value) == SKR_MACHINE_OK);
        assert(value == UINT32_C(0x80001234));
        value = UINT32_C(0x12345678);
        assert(skr_x64_empty_pci_config_access(&a, 0xcfc, 4, 0, &value) ==
               (bit == 31 ? SKR_MACHINE_OK : SKR_MACHINE_UNMAPPED));
        assert(value == (bit == 31 ? UINT32_MAX : UINT32_C(0x12345678)));
        assert(skr_x64_empty_pci_config_access(&b, 0xcfc, 4, 0, &value) == SKR_MACHINE_OK);
        assert(value == UINT32_MAX);
        assert(a.address == expected && b.address == UINT32_C(0x80001234));
    }
}

int main(void) {
    check_latch_isolation();
    check_empty_bus();
    check_rejected_shapes();
    puts("Empty legacy PCI mechanism 1 config: PASS");
    return 0;
}
