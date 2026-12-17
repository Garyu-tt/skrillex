/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_pit8254.h"

enum {
    ACCESS_LATCH = 0,
    ACCESS_LOW = 1,
    ACCESS_HIGH = 2,
    ACCESS_LOW_HIGH = 3,
    MODE_INTERRUPT_ON_TERMINAL_COUNT = 0,
    MODE_RATE_GENERATOR = 2,
    MODE_SQUARE_WAVE = 3,
    MODE_SOFTWARE_STROBE = 4,
    FULL_DIVISOR = 65536
};

void skr_x64_pit8254_init(SkrX64Pit8254 *pit) {
    if (pit) *pit = (SkrX64Pit8254){0};
}
static SkrX64Pit8254Channel channel0_get(const SkrX64Pit8254 *pit) {
    SkrX64Pit8254Channel channel = {
        .reload = pit->reload,
        .counter = pit->counter,
        .write_latch = pit->write_latch,
        .read_latch = pit->read_latch,
        .access_mode = pit->access_mode,
        .mode = pit->mode,
        .write_phase = pit->write_phase,
        .read_phase = pit->read_phase,
        .latch_phase = pit->latch_phase,
        .latch_valid = pit->latch_valid,
        .status_latch = pit->status_latch,
        .status_valid = pit->status_valid,
        .null_count = pit->null_count,
        .armed = pit->armed,
        .gate = 1,
        .output = pit->output
    };
    return channel;
}

static void channel0_put(SkrX64Pit8254 *pit,
                         const SkrX64Pit8254Channel *channel) {
    pit->reload = channel->reload;
    pit->counter = channel->counter;
    pit->write_latch = channel->write_latch;
    pit->read_latch = channel->read_latch;
    pit->access_mode = channel->access_mode;
    pit->mode = channel->mode;
    pit->write_phase = channel->write_phase;
    pit->read_phase = channel->read_phase;
    pit->latch_phase = channel->latch_phase;
    pit->latch_valid = channel->latch_valid;
    pit->status_latch = channel->status_latch;
    pit->status_valid = channel->status_valid;
    pit->null_count = channel->null_count;
    pit->armed = channel->armed;
    pit->output = channel->output;
}

static uint16_t visible_count(const SkrX64Pit8254Channel *channel) {
    return channel->counter == FULL_DIVISOR ? 0 : (uint16_t)channel->counter;
}

static void update_periodic_output(SkrX64Pit8254Channel *channel) {
    if (channel->mode == MODE_RATE_GENERATOR) {
        channel->output = (uint8_t)(channel->null_count || !channel->gate ||
                                    channel->counter != 1);
    } else if (channel->mode == MODE_SQUARE_WAVE) {
        if (channel->null_count || !channel->gate) {
            channel->output = 1;
        } else {
            const uint32_t phase = channel->reload - channel->counter;
            channel->output = (uint8_t)(phase < (channel->reload + 1) / 2);
        }
    }
}

static int load_count(SkrX64Pit8254Channel *channel, uint16_t raw,
                      unsigned channel_number) {
    const uint32_t count = raw ? raw : FULL_DIVISOR;
    if (channel_number == 2 && channel->mode == MODE_RATE_GENERATOR &&
        count == 1)
        return 0;
    channel->reload = count;
    if (channel->mode == MODE_SOFTWARE_STROBE) {
        /* CR is full. Keep the old CE and OUT until the next CLK transfers
         * the count. Partial writes never get here. Preserve latched reads. */
        channel->armed = 1;
        channel->null_count = 1;
        return 1;
    }
    channel->counter = count;
    channel->armed = 1;
    channel->null_count = 0;
    channel->latch_valid = 0;
    channel->latch_phase = 0;
    channel->read_phase = 0;
    channel->output = (uint8_t)(channel->mode !=
                                MODE_INTERRUPT_ON_TERMINAL_COUNT);
    update_periodic_output(channel);
    return 1;
}

static void latch_count(SkrX64Pit8254Channel *channel) {
    if (!channel->latch_valid) {
        channel->read_latch = visible_count(channel);
        channel->latch_valid = 1;
        channel->latch_phase = 0;
    }
}

static uint8_t status_byte(const SkrX64Pit8254Channel *channel) {
    return (uint8_t)((channel->output << 7) |
                     (channel->null_count << 6) |
                     (channel->access_mode << 4) | (channel->mode << 1));
}

static int counter_command(SkrX64Pit8254Channel *channel, unsigned number,
                           unsigned access, unsigned mode) {
    if (access == ACCESS_LATCH) {
        if (!channel->access_mode) return 0;
        latch_count(channel);
        return 1;
    }
    if (mode == 6) mode = MODE_RATE_GENERATOR;
    if (mode == 7) mode = MODE_SQUARE_WAVE;
    if (mode != MODE_INTERRUPT_ON_TERMINAL_COUNT &&
        mode != MODE_RATE_GENERATOR && mode != MODE_SQUARE_WAVE &&
        mode != MODE_SOFTWARE_STROBE)
        return 0;
    if (number == 2 && mode == MODE_SQUARE_WAVE) return 0;
    const uint8_t gate = channel->gate;
    *channel = (SkrX64Pit8254Channel){
        .access_mode = (uint8_t)access,
        .mode = (uint8_t)mode,
        .null_count = 1,
        .gate = gate,
        .output = (uint8_t)(mode != MODE_INTERRUPT_ON_TERMINAL_COUNT)
    };
    return 1;
}

static int read_back(SkrX64Pit8254 *pit, uint8_t value) {
    const unsigned selected = (value >> 1) & 7u;
    if ((value & 1u) || !selected || (value & 0x30u) == 0x30u ||
        (selected & 2u))
        return 0;

    SkrX64Pit8254Channel channel0 = channel0_get(pit);
    if ((selected & 1u) && !channel0.access_mode) return 0;
    if ((selected & 4u) && !pit->channel2.access_mode) return 0;

    if (selected & 1u) {
        if (!(value & 0x20u)) latch_count(&channel0);
        if (!(value & 0x10u) && !channel0.status_valid) {
            channel0.status_latch = status_byte(&channel0);
            channel0.status_valid = 1;
        }
        channel0_put(pit, &channel0);
    }
    if (selected & 4u) {
        if (!(value & 0x20u)) latch_count(&pit->channel2);
        if (!(value & 0x10u) && !pit->channel2.status_valid) {
            pit->channel2.status_latch = status_byte(&pit->channel2);
            pit->channel2.status_valid = 1;
        }
    }
    return 1;
}

static int command_write(SkrX64Pit8254 *pit, uint8_t value) {
    const unsigned number = value >> 6;
    const unsigned access = (value >> 4) & 3u;
    const unsigned mode = (value >> 1) & 7u;
    if (number == 3) return read_back(pit, value);
    if (number == 1 || (value & 1u)) return 0;
    if (number == 0) {
        SkrX64Pit8254Channel channel0 = channel0_get(pit);
        if (!counter_command(&channel0, 0, access, mode)) return 0;
        channel0_put(pit, &channel0);
        return 1;
    }
    return counter_command(&pit->channel2, 2, access, mode);
}

static int data_write(SkrX64Pit8254Channel *channel, unsigned number,
                      uint8_t value) {
    switch (channel->access_mode) {
        case ACCESS_LOW:
            return load_count(channel, value, number);
        case ACCESS_HIGH:
            return load_count(channel, (uint16_t)value << 8, number);
        case ACCESS_LOW_HIGH:
            if (!channel->write_phase) {
                channel->write_latch = value;
                channel->write_phase = 1;
            } else {
                const uint16_t raw = (uint16_t)(channel->write_latch |
                                                (uint16_t)value << 8);
                if (!load_count(channel, raw, number)) return 0;
                channel->write_phase = 0;
            }
            return 1;
        default:
            return 0;
    }
}

static int data_read(SkrX64Pit8254Channel *channel, uint8_t *value) {
    if (!channel->access_mode) return 0;
    if (channel->status_valid) {
        *value = channel->status_latch;
        channel->status_valid = 0;
        return 1;
    }
    if (channel->null_count && !channel->latch_valid &&
        !(channel->mode == MODE_SOFTWARE_STROBE && channel->reload)) return 0;

    const uint16_t count = channel->latch_valid ? channel->read_latch
                                                 : visible_count(channel);
    uint8_t *phase = channel->latch_valid ? &channel->latch_phase
                                          : &channel->read_phase;
    switch (channel->access_mode) {
        case ACCESS_LOW:
            *value = (uint8_t)count;
            if (channel->latch_valid) channel->latch_valid = 0;
            return 1;
        case ACCESS_HIGH:
            *value = (uint8_t)(count >> 8);
            if (channel->latch_valid) channel->latch_valid = 0;
            return 1;
        case ACCESS_LOW_HIGH:
            if (!*phase) {
                *value = (uint8_t)count;
                *phase = 1;
            } else {
                *value = (uint8_t)(count >> 8);
                *phase = 0;
                if (channel->latch_valid) channel->latch_valid = 0;
            }
            return 1;
        default:
            return 0;
    }
}

static void add_expirations(SkrX64Pit8254 *pit, uint64_t count) {
    if (UINT64_MAX - pit->expirations < count) pit->expirations = UINT64_MAX;
    else pit->expirations += count;
}

static void irq0_edge(SkrX64Pic8259 *pic) {
    if (!pic) return;
    (void)skr_x64_pic8259_set_irq(pic, 0, 1);
    (void)skr_x64_pic8259_set_irq(pic, 0, 0);
}

/* Intel 8254, mode 4. One load clock, N enabled decrements, then a
 * one-clock low pulse. Only the trailing edge reaches the IRQ input.
 * The counting element wraps after terminal count, without retriggering. */
static uint64_t advance_strobe(SkrX64Pit8254Channel *channel, uint64_t ticks) {
    if (!channel->reload || !ticks) return 0;
    uint64_t edges = 0;
    if (!channel->output) {
        channel->output = 1;
        ++edges;
        /* A complete new write during the pulse also loads on this edge. */
        if (!channel->null_count) channel->armed = 0;
    }
    if (channel->null_count) {
        channel->counter = channel->reload;
        channel->null_count = 0;
        --ticks;
    }
    if (!channel->gate || !ticks) return edges;
    if (channel->armed && ticks >= channel->counter) {
        if (ticks == channel->counter) {
            channel->output = 0;
        } else {
            channel->armed = 0;
            ++edges;
        }
    }
    channel->counter = (uint16_t)(channel->counter - (uint32_t)ticks);
    return edges;
}

uint32_t skr_x64_pit8254_deadline(const SkrX64Pit8254 *pit) {
    if (!pit || !pit->armed) return 0;
    if (pit->mode != MODE_SOFTWARE_STROBE) return pit->counter;
    if (!pit->output) return 1;
    return pit->null_count ? pit->reload + 2 : pit->counter + 1;
}

static uint64_t advance_counter(SkrX64Pit8254Channel *channel,
                                uint64_t ticks) {
    if (channel->mode == MODE_SOFTWARE_STROBE)
        return advance_strobe(channel, ticks);
    if (!channel->armed || !channel->reload || !channel->gate || !ticks)
        return 0;
    if (channel->mode == MODE_INTERRUPT_ON_TERMINAL_COUNT) {
        if (ticks < channel->counter) {
            channel->counter -= (uint32_t)ticks;
            return 0;
        }
        channel->counter = 0;
        channel->armed = 0;
        channel->output = 1;
        return 1;
    }
    if (channel->mode != MODE_RATE_GENERATOR &&
        channel->mode != MODE_SQUARE_WAVE)
        return 0;
    uint64_t expirations = 0;
    if (ticks < channel->counter) {
        channel->counter -= (uint32_t)ticks;
    } else {
        ticks -= channel->counter;
        expirations = 1 + ticks / channel->reload;
        channel->counter = channel->reload -
                           (uint32_t)(ticks % channel->reload);
    }
    update_periodic_output(channel);
    return expirations;
}

uint64_t skr_x64_pit8254_advance(SkrX64Pit8254 *pit, SkrX64Pic8259 *pic,
                                uint64_t ticks) {
    if (!pit || !ticks) return 0;
    SkrX64Pit8254Channel channel0 = channel0_get(pit);
    const uint64_t expirations = advance_counter(&channel0, ticks);
    channel0_put(pit, &channel0);
    (void)advance_counter(&pit->channel2, ticks);
    add_expirations(pit, expirations);
    if (expirations) irq0_edge(pic);
    return expirations;
}

static void speaker_write(SkrX64Pit8254 *pit, uint8_t value) {
    SkrX64Pit8254Channel *channel = &pit->channel2;
    const uint8_t gate = value & 1u;
    if (gate != channel->gate) {
        channel->gate = gate;
        if (channel->mode == MODE_RATE_GENERATOR) {
            if (!channel->null_count) channel->counter = channel->reload;
            channel->output = 1;
        }
    }
    pit->speaker = value & 3u;
}

SkrMachineStatus skr_x64_pit8254_port_io(void *context, uint16_t port,
                                        unsigned width, unsigned write,
                                        uint32_t *value) {
    if (port != SKR_X64_PIT8254_CHANNEL0 &&
        port != SKR_X64_PIT8254_CHANNEL2 &&
        port != SKR_X64_PIT8254_COMMAND &&
        port != SKR_X64_PIT8254_SPEAKER)
        return SKR_MACHINE_UNMAPPED;
    SkrX64Pit8254 *pit = context;
    if (!pit || !value) return SKR_MACHINE_INVALID_ARGUMENT;
    if (width != 1 || write > 1) return SKR_MACHINE_DEVICE_FAULT;
    if (!write && port == SKR_X64_PIT8254_COMMAND) return SKR_MACHINE_DEVICE_FAULT;

    SkrX64Pit8254 next = *pit;
    int valid;
    uint8_t byte = 0;
    if (port == SKR_X64_PIT8254_COMMAND) {
        valid = command_write(&next, (uint8_t)*value);
    } else if (port == SKR_X64_PIT8254_SPEAKER) {
        if (write) {
            speaker_write(&next, (uint8_t)*value);
        } else {
            byte = (uint8_t)(next.speaker | (next.channel2.output << 5));
        }
        valid = 1;
    } else {
        SkrX64Pit8254Channel channel0;
        SkrX64Pit8254Channel *channel;
        const unsigned number = port == SKR_X64_PIT8254_CHANNEL0 ? 0u : 2u;
        if (!number) {
            channel0 = channel0_get(&next);
            channel = &channel0;
        } else {
            channel = &next.channel2;
        }
        if (write) valid = data_write(channel, number, (uint8_t)*value);
        else valid = data_read(channel, &byte);
        if (!number && valid) channel0_put(&next, channel);
    }
    if (!valid) return SKR_MACHINE_DEVICE_FAULT;
    *pit = next;
    if (!write) *value = byte;
    return SKR_MACHINE_OK;
}
