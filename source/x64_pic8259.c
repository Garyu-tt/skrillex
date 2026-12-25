/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_pic8259.h"

enum {
    IRQ_COUNT = 16,
    IRQ_PER_CHIP = 8,
    CASCADE_IRQ = 2,
    MASTER_ELCR_MASK = 0xf8,
    SLAVE_ELCR_MASK = 0xde
};

typedef struct PicOffer {
    int master_irq;
    int slave_irq;
    uint8_t vector;
} PicOffer;

static unsigned irq_rank(const SkrX64Pic8259Chip *chip, unsigned irq) {
    return (irq + IRQ_PER_CHIP - ((chip->lowest_priority + 1u) & 7u)) & 7u;
}
static int first_by_priority(const SkrX64Pic8259Chip *chip, uint8_t bits) {
    if (!bits) return -1; /* Polled before every block; usually nothing is pending. */
    for (unsigned rank = 0; rank < IRQ_PER_CHIP; ++rank) {
        const unsigned irq = (chip->lowest_priority + 1u + rank) & 7u;
        if (bits & (uint8_t)(1u << irq)) return (int)irq;
    }
    return -1;
}

static int select_pending(const SkrX64Pic8259Chip *chip, uint8_t irr) {
    const int pending = first_by_priority(chip, (uint8_t)(irr & (uint8_t)~chip->imr));
    if (pending < 0) return -1;
    const int active = first_by_priority(chip, chip->isr);
    if (active >= 0 && irq_rank(chip, (unsigned)pending) >=
                           irq_rank(chip, (unsigned)active))
        return -1;
    return pending;
}

static int pic_offer(const SkrX64Pic8259 *pic, PicOffer *offer) {
    const int slave_irq = select_pending(&pic->slave, pic->slave.irr);
    uint8_t master_irr = pic->master.irr;
    if (slave_irq >= 0) master_irr |= (uint8_t)(1u << CASCADE_IRQ);
    const int master_irq = select_pending(&pic->master, master_irr);
    if (master_irq < 0) return 0;
    offer->master_irq = master_irq;
    offer->slave_irq = master_irq == CASCADE_IRQ ? slave_irq : -1;
    if (offer->slave_irq >= 0)
        offer->vector = (uint8_t)(pic->slave.vector_base + offer->slave_irq);
    else
        offer->vector = (uint8_t)(pic->master.vector_base + master_irq);
    return 1;
}

static void refresh_level_chip(SkrX64Pic8259 *pic, unsigned slave) {
    SkrX64Pic8259Chip *chip = slave ? &pic->slave : &pic->master;
    const unsigned shift = slave ? IRQ_PER_CHIP : 0;
    const uint8_t levels = (uint8_t)(pic->line_level >> shift);
    const uint8_t level_mask = (uint8_t)(pic->elcr >> shift);
    const uint8_t eligible = (uint8_t)(levels & level_mask & (uint8_t)~chip->isr);
    chip->irr = (uint8_t)((chip->irr & (uint8_t)~level_mask) | eligible);
}

static void acknowledge(SkrX64Pic8259Chip *chip, unsigned irq) {
    const uint8_t bit = (uint8_t)(1u << irq);
    chip->irr &= (uint8_t)~bit;
    if (!chip->auto_eoi) chip->isr |= bit;
}

void skr_x64_pic8259_init(SkrX64Pic8259 *pic) {
    if (!pic) return;
    *pic = (SkrX64Pic8259){
        .master = {.imr = 0xff, .vector_base = 0x08, .lowest_priority = 7},
        .slave = {.imr = 0xff, .vector_base = 0x70, .lowest_priority = 7}
    };
}

int skr_x64_pic8259_set_irq(SkrX64Pic8259 *pic, unsigned irq, unsigned level) {
    if (!pic || irq >= IRQ_COUNT || irq == CASCADE_IRQ || level > 1) return 0;
    SkrX64Pic8259Chip *chip = irq < IRQ_PER_CHIP ? &pic->master : &pic->slave;
    const unsigned local_irq = irq & 7u;
    const uint16_t global_bit = (uint16_t)(1u << irq);
    const uint8_t bit = (uint8_t)(1u << local_irq);
    const int was_high = (pic->line_level & global_bit) != 0;
    if (level) pic->line_level |= global_bit;
    else pic->line_level &= (uint16_t)~global_bit;
    if (pic->elcr & global_bit) {
        if (level && !(chip->isr & bit)) chip->irr |= bit;
        else chip->irr &= (uint8_t)~bit;
    } else if (level && !was_high) {
        chip->irr |= bit;
    }
    return 1;
}

int skr_x64_pic8259_peek(const SkrX64Pic8259 *pic, uint8_t *vector) {
    PicOffer offer;
    if (!pic || !vector || !pic_offer(pic, &offer)) return 0;
    *vector = offer.vector;
    return 1;
}

int skr_x64_pic8259_accept(SkrX64Pic8259 *pic, unsigned vector) {
    PicOffer offer;
    if (!pic || vector > UINT8_MAX || !pic_offer(pic, &offer) ||
        offer.vector != vector)
        return 0;
    acknowledge(&pic->master, (unsigned)offer.master_irq);
    if (offer.slave_irq >= 0) acknowledge(&pic->slave, (unsigned)offer.slave_irq);
    if (pic->master.auto_eoi) refresh_level_chip(pic, 0);
    if (offer.slave_irq >= 0 && pic->slave.auto_eoi) refresh_level_chip(pic, 1);
    ++pic->accepted;
    return 1;
}

static int source_peek(void *context, uint8_t *vector) {
    return skr_x64_pic8259_peek(context, vector);
}

static int source_accept(void *context, unsigned vector) {
    return skr_x64_pic8259_accept(context, vector);
}

SkrX64InterruptSource skr_x64_pic8259_source(SkrX64Pic8259 *pic) {
    return (SkrX64InterruptSource){
        .context = pic,
        .peek = source_peek,
        .accept = source_accept
    };
}

static void refresh_after_eoi(SkrX64Pic8259 *pic, unsigned slave) {
    refresh_level_chip(pic, slave);
}

static int chip_eoi(SkrX64Pic8259 *pic, unsigned slave, int specific,
                    unsigned selected, int rotate) {
    SkrX64Pic8259Chip *chip = slave ? &pic->slave : &pic->master;
    int irq = specific ? (int)(selected & 7u) : first_by_priority(chip, chip->isr);
    if (irq >= 0) chip->isr &= (uint8_t)~(uint8_t)(1u << (unsigned)irq);
    if (rotate && irq >= 0) chip->lowest_priority = (uint8_t)irq;
    refresh_after_eoi(pic, slave);
    return 1;
}

static int command_write(SkrX64Pic8259 *pic, unsigned slave, uint8_t value) {
    SkrX64Pic8259Chip *chip = slave ? &pic->slave : &pic->master;
    if (value & 0x10u) {
        /* LTIM and reserved high bits are not silently approximated. */
        if (value & 0xe8u) return 0;
        chip->irr = 0;
        chip->isr = 0;
        chip->imr = 0;
        chip->init_step = 2;
        chip->expect_icw4 = value & 1u;
        chip->single = (value >> 1) & 1u;
        chip->auto_eoi = 0;
        chip->read_isr = 0;
        chip->lowest_priority = 7;
        return 1;
    }
    if (value & 0x08u) {
        if (value & 0xf4u) return 0;
        if (value & 0x02u) chip->read_isr = value & 1u;
        return 1;
    }
    switch ((value >> 5) & 7u) {
        case 0:
            return (value & 7u) == 0;
        case 1:
            return chip_eoi(pic, slave, 0, 0, 0);
        case 3:
            return chip_eoi(pic, slave, 1, value, 0);
        case 5:
            return chip_eoi(pic, slave, 0, 0, 1);
        case 6:
            chip->lowest_priority = value & 7u;
            return 1;
        case 7:
            return chip_eoi(pic, slave, 1, value, 1);
        default:
            return 0;
    }
}

static int data_write(SkrX64Pic8259Chip *chip, uint8_t value) {
    switch (chip->init_step) {
        case 0:
            chip->imr = value;
            return 1;
        case 2:
            chip->vector_base = value & 0xf8u;
            chip->init_step = chip->single ? (chip->expect_icw4 ? 4u : 0u) : 3u;
            return 1;
        case 3:
            chip->init_step = chip->expect_icw4 ? 4u : 0u;
            return 1;
        case 4:
            if (!(value & 1u) || (value & 0xfcu)) return 0;
            chip->auto_eoi = (value >> 1) & 1u;
            chip->init_step = 0;
            return 1;
        default:
            return 0;
    }
}

static int owned_port(uint16_t port) {
    return port == SKR_X64_PIC8259_MASTER_COMMAND ||
           port == SKR_X64_PIC8259_MASTER_DATA ||
           port == SKR_X64_PIC8259_SLAVE_COMMAND ||
           port == SKR_X64_PIC8259_SLAVE_DATA ||
           port == SKR_X64_PIC8259_MASTER_ELCR ||
           port == SKR_X64_PIC8259_SLAVE_ELCR;
}

SkrMachineStatus skr_x64_pic8259_port_io(void *context, uint16_t port,
                                        unsigned width, unsigned write,
                                        uint32_t *value) {
    SkrX64Pic8259 *pic = context;
    if (!owned_port(port)) return SKR_MACHINE_UNMAPPED;
    if (!pic || !value) return SKR_MACHINE_INVALID_ARGUMENT;
    if (width != 1 || write > 1) return SKR_MACHINE_DEVICE_FAULT;
    const unsigned slave = port == SKR_X64_PIC8259_SLAVE_COMMAND ||
                           port == SKR_X64_PIC8259_SLAVE_DATA ||
                           port == SKR_X64_PIC8259_SLAVE_ELCR;
    SkrX64Pic8259Chip *chip = slave ? &pic->slave : &pic->master;
    if (!write) {
        uint8_t result;
        if (port == SKR_X64_PIC8259_MASTER_COMMAND ||
            port == SKR_X64_PIC8259_SLAVE_COMMAND)
            result = chip->read_isr ? chip->isr : chip->irr;
        else if (port == SKR_X64_PIC8259_MASTER_DATA ||
                 port == SKR_X64_PIC8259_SLAVE_DATA)
            result = chip->imr;
        else
            result = (uint8_t)(pic->elcr >> (slave ? 8 : 0));
        *value = result;
        return SKR_MACHINE_OK;
    }

    SkrX64Pic8259 next = *pic;
    const uint8_t byte = (uint8_t)*value;
    int valid;
    if (port == SKR_X64_PIC8259_MASTER_COMMAND ||
        port == SKR_X64_PIC8259_SLAVE_COMMAND)
        valid = command_write(&next, slave, byte);
    else if (port == SKR_X64_PIC8259_MASTER_DATA ||
             port == SKR_X64_PIC8259_SLAVE_DATA)
        valid = data_write(slave ? &next.slave : &next.master, byte);
    else {
        const uint16_t mask = slave ? (uint16_t)(SLAVE_ELCR_MASK << 8) :
                                      (uint16_t)MASTER_ELCR_MASK;
        const uint16_t shifted = (uint16_t)byte << (slave ? 8 : 0);
        next.elcr = (uint16_t)((next.elcr & (uint16_t)~mask) | (shifted & mask));
        refresh_level_chip(&next, slave);
        valid = 1;
    }
    if (!valid) return SKR_MACHINE_DEVICE_FAULT;
    *pic = next;
    return SKR_MACHINE_OK;
}
