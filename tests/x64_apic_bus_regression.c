/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_apic_bus.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct FakePic { int pending; unsigned accepted; } FakePic;
static int pic_peek(void *context, uint8_t *vector) {
    const FakePic *pic = context;
    if (!pic->pending) return 0;
    *vector = 0x30;
    return 1;
}
static int pic_accept(void *context, unsigned vector) {
    FakePic *pic = context;
    if (!pic->pending || vector != 0x30) return 0;
    pic->pending = 0;
    ++pic->accepted;
    return 1;
}

static uint32_t rd(const SkrX64ApicBus *bus, unsigned cpu, unsigned offset) {
    uint32_t v = 0;
    assert(skr_x64_apic_bus_read(bus, cpu, offset, &v));
    return v;
}
static void wr(SkrX64ApicBus *bus, unsigned cpu, unsigned offset, uint32_t v) {
    assert(skr_x64_apic_bus_write(bus, cpu, offset, v));
}
static int offered(SkrX64ApicBus *bus, unsigned cpu) {
    const SkrX64InterruptSource s = skr_x64_apic_bus_source(bus, cpu);
    uint8_t v = 0;
    return s.peek(s.context, &v) ? v : -1;
}
static void take(SkrX64ApicBus *bus, unsigned cpu, unsigned vector) {
    const SkrX64InterruptSource s = skr_x64_apic_bus_source(bus, cpu);
    assert(offered(bus, cpu) == (int)vector && s.accept(s.context, vector));
}

static void check_startup(SkrX64ApicBus *bus) {
    uint32_t address = 0;
    assert(!skr_x64_apic_bus_take_startup(bus, 1, &address));
    /* Linux: INIT assert, INIT de-assert, then two SIPIs, to CPU 1 only. */
    wr(bus, 0, 0x310, 1u << 24);
    wr(bus, 0, 0x300, 0x00c500);
    wr(bus, 0, 0x300, 0x008500);
    wr(bus, 0, 0x300, 0x000699);
    wr(bus, 0, 0x300, 0x000699);
    assert(bus->cpu[2].state == SKR_X64_APIC_CPU_WAIT_SIPI);
    assert(skr_x64_apic_bus_take_startup(bus, 1, &address) && address == 0x99000);
    assert(!skr_x64_apic_bus_take_startup(bus, 1, &address));
    wr(bus, 0, 0x300, 0x000699); /* ignored by a running CPU */
    assert(!skr_x64_apic_bus_take_startup(bus, 1, &address));
}

static void check_ipi(SkrX64ApicBus *bus) {
    for (unsigned i = 0; i < 3; ++i) wr(bus, i, 0xf0, 0x1ff);
    wr(bus, 0, 0x310, 1u << 24);
    wr(bus, 0, 0x300, 0xf2);
    assert(offered(bus, 1) == 0xf2 && offered(bus, 2) == -1 && offered(bus, 0) == -1);
    take(bus, 1, 0xf2);
    assert(rd(bus, 1, 0x170) & (1u << (0xf2 - 0xe0)));
    wr(bus, 1, 0x300, 0x000c00fd); /* all excluding self */
    assert(offered(bus, 0) == 0xfd && offered(bus, 2) == 0xfd);
    assert(offered(bus, 1) == -1); /* same class still in service */
    wr(bus, 1, 0xb0, 0);
    assert(offered(bus, 1) == -1);
    take(bus, 0, 0xfd);
    take(bus, 2, 0xfd);
    wr(bus, 0, 0xb0, 0);
    wr(bus, 2, 0xb0, 0);
    /* Logical flat destination. */
    for (unsigned i = 0; i < 3; ++i) wr(bus, i, 0xd0, (1u << i) << 24);
    wr(bus, 0, 0x310, 6u << 24);
    wr(bus, 0, 0x300, 0x8e1);
    assert(offered(bus, 1) == 0xe1 && offered(bus, 2) == 0xe1 && offered(bus, 0) == -1);
    take(bus, 1, 0xe1);
    take(bus, 2, 0xe1);
    wr(bus, 1, 0xb0, 0);
    wr(bus, 2, 0xb0, 0);
}

static void check_timer(SkrX64ApicBus *bus) {
    wr(bus, 1, 0x3e0, 0x3);             /* divide by 16 */
    wr(bus, 1, 0x320, 0x200ec);         /* periodic, vector 0xec */
    wr(bus, 1, 0x380, 100);
    skr_x64_apic_bus_advance(bus, 1599);
    assert(rd(bus, 1, 0x390) == 1 && offered(bus, 1) == -1);
    skr_x64_apic_bus_advance(bus, 1);
    assert(rd(bus, 1, 0x390) == 100);
    take(bus, 1, 0xec);
    wr(bus, 1, 0xb0, 0);
    skr_x64_apic_bus_advance(bus, 16 * 250); /* two and a half periods */
    assert(rd(bus, 1, 0x390) == 50);
    take(bus, 1, 0xec);
    wr(bus, 1, 0xb0, 0);
    assert(offered(bus, 1) == -1);
    wr(bus, 1, 0x3e0, 0xb);             /* divide by 1 */
    wr(bus, 1, 0x320, 0xec);            /* one shot */
    wr(bus, 1, 0x380, 5);
    skr_x64_apic_bus_advance(bus, 9);
    assert(rd(bus, 1, 0x390) == 0);
    take(bus, 1, 0xec);
    wr(bus, 1, 0xb0, 0);
}

static void check_virtual_wire(SkrX64ApicBus *bus, FakePic *pic) {
    pic->pending = 1;
    assert(offered(bus, 1) == -1);
    take(bus, 0, 0x30);
    assert(pic->accepted == 1);
    pic->pending = 1;
    wr(bus, 0, 0x350, 0x10700); /* masked LINT0 blocks an enabled APIC */
    assert(offered(bus, 0) == -1);
    wr(bus, 0, 0x350, 0x700);
    assert(offered(bus, 0) == 0x30);
    pic->pending = 0;
}

static void check_table(void) {
    uint8_t t[256];
    const size_t n = skr_x64_mptable_build(t, sizeof t, 0x9fc00, 3, 0x600, 0x1fbff);
    assert(n == 16 + 44 + 3 * 20 + 24 && !memcmp(t, "_MP_", 4) && !memcmp(t + 16, "PCMP", 4));
    unsigned a = 0, b = 0;
    for (size_t i = 0; i < 16; ++i) a += t[i];
    for (size_t i = 16; i < n; ++i) b += t[i];
    assert(!(a & 0xff) && !(b & 0xff));
    assert(t[16 + 44 + 3] == 3 && t[16 + 44 + 20 + 3] == 1 && t[16 + 34] == 6);
    assert(!skr_x64_mptable_build(t, n - 1, 0x9fc00, 3, 0, 0));
    assert(!skr_x64_mptable_build(t, sizeof t, 0x9fc01, 3, 0, 0));
    assert(!skr_x64_mptable_build(t, sizeof t, 0x9fc00, 5, 0, 0));
}

int main(void) {
    static SkrX64ApicBus bus;
    FakePic pic = {0};
    const SkrX64InterruptSource external = {.context = &pic, .peek = pic_peek, .accept = pic_accept};
    assert(!skr_x64_apic_bus_init(&bus, 0, NULL) && !skr_x64_apic_bus_init(&bus, 5, NULL));
    assert(skr_x64_apic_bus_init(&bus, 3, &external));
    assert(rd(&bus, 2, 0x20) == 2u << 24);
    check_startup(&bus);
    check_ipi(&bus);
    check_timer(&bus);
    check_virtual_wire(&bus, &pic);
    check_table();
    puts("x64 apic bus regression passed");
    return 0;
}
