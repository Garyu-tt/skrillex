/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "skrillex/x64_rtc.h"

/* MC146818-compatible PC interface. See DS12885/DS12887, tables 2 and 3,
 * registers A-D. CMOS is private to a machine. The replay profile has
 * no DST, square-wave output pin or external NMI producer. */
enum {
    SEC = 0, MINUTE = 2, HOUR = 4, DOW = 6, DOM, MONTH, YEAR,
    A = 10, B, C, D, CENTURY = 0x32,
    MODE24 = 2, BINARY = 4, UF = 16, AF = 32, PF = 64, IRQF = 128, SET = 128,
    HZ = SKR_X64_RTC_HZ, DAY = 86400
};

static unsigned decode(unsigned x, unsigned mode) {
    if (mode & BINARY) return x;
    if ((x & 15) > 9 || (x >> 4) > 9) return 255;
    return (x >> 4) * 10 + (x & 15);
}

static uint8_t encode(unsigned x, unsigned mode) {
    return (uint8_t)((mode & BINARY) ? x : (x / 10) * 16 + x % 10);
}

static unsigned clock_field(unsigned reg, unsigned x, unsigned mode) {
    if (reg != HOUR || (mode & MODE24)) return decode(x, mode);
    const unsigned h = decode(x & 127, mode);
    return h && h <= 12 ? h % 12 + ((x & 128) ? 12 : 0) : 255;
}

static uint8_t format_field(unsigned reg, unsigned x, unsigned mode) {
    if (reg != HOUR || (mode & MODE24)) return encode(x, mode);
    return (uint8_t)(encode((x + 11) % 12 + 1, mode) | (x >= 12 ? 128 : 0));
}

static void format_change(uint8_t *ram, unsigned mode) {
    for (unsigned i = 0; i <= YEAR; ++i) {
        if (i < DOW && (i & 1) && ram[i] >= 0xc0) continue;
        const unsigned reg = i < DOW ? i & ~1u : i;
        const unsigned n = clock_field(reg, ram[i], ram[B]);
        if (n <= 99) ram[i] = format_field(reg, n, mode);
    }
    const unsigned century = decode(ram[CENTURY], ram[B]);
    if (century <= 99) ram[CENTURY] = encode(century, mode);
}

static unsigned month_length(unsigned m, unsigned y) {
    static const uint8_t lengths[] = {0,31,28,31,30,31,30,31,31,30,31,30,31};
    return lengths[m] + (m == 2 && y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

static void advance_date(uint8_t *ram, uint64_t days) {
    const unsigned mode = ram[B];
    unsigned m = decode(ram[MONTH], mode), d = decode(ram[DOM], mode);
    unsigned dow = decode(ram[DOW], mode);
    const unsigned yy = decode(ram[YEAR], mode), century = decode(ram[CENTURY], mode);
    if (!m || m > 12 || yy > 99 || century > 99) return;
    unsigned y = 100 * century + yy;
    if (!d || d > month_length(m, y)) return;
    if (dow && dow <= 7)
        ram[DOW] = encode(1 + (dow - 1 + (unsigned)(days % 7)) % 7, mode);
    /* Bound large advances by the 400-year Gregorian cycle. */
    y = (y + (unsigned)((days / 146097) % 25) * 400) % 10000;
    d += (unsigned)(days % 146097);
    while (d > month_length(m, y)) {
        d -= month_length(m, y);
        if (++m == 13) { m = 1; y = (y + 1) % 10000; }
    }
    ram[MONTH] = encode(m, mode);
    ram[DOM] = encode(d, mode);
    ram[YEAR] = encode(y % 100, mode);
    ram[CENTURY] = encode(y / 100, mode);
}

static unsigned time_of_day(const uint8_t *ram) {
    const unsigned h = clock_field(HOUR, ram[HOUR], ram[B]);
    const unsigned m = decode(ram[MINUTE], ram[B]), s = decode(ram[SEC], ram[B]);
    return h < 24 && m < 60 && s < 60 ? h * 3600 + m * 60 + s : DAY;
}

/* Delay to the first matching second, including across midnight. */
static unsigned next_alarm(const uint8_t *ram, unsigned now) {
    const unsigned h = clock_field(HOUR, ram[HOUR + 1], ram[B]);
    const unsigned m = decode(ram[MINUTE + 1], ram[B]);
    const unsigned s = decode(ram[SEC + 1], ram[B]);
    const int any_h = ram[HOUR + 1] >= 0xc0, any_m = ram[MINUTE + 1] >= 0xc0;
    const int any_s = ram[SEC + 1] >= 0xc0;
    if (now >= DAY || (!any_h && h >= 24) || (!any_m && m >= 60) || (!any_s && s >= 60))
        return 0;
    unsigned at = now + 1;
    if (!any_s) at += (60 + s - at % 60) % 60;
    if (!any_m && at / 60 % 60 != m) {
        at += ((60 + m - at / 60 % 60) % 60) * 60;
        at = at / 60 * 60 + (any_s ? 0 : s);
    }
    if (!any_h && at / 3600 % 24 != h) {
        at += ((24 + h - at / 3600 % 24) % 24) * 3600;
        at = at / 3600 * 3600 + (any_m ? 0 : m * 60) + (any_s ? 0 : s);
    }
    return at - now;
}

static unsigned rate(unsigned a) {
    const unsigned rs = a & 15;
    if (rs < 3) return rs == 1 ? 256 : rs == 2 ? 128 : 0;
    return 32768u >> (rs - 1);
}

static void signal_irq(SkrX64Rtc *rtc) {
    uint8_t *r = rtc->ram;
    const unsigned high = !!(r[B] & r[C] & (PF | AF | UF));
    r[C] = (uint8_t)((r[C] & ~IRQF) | (high ? IRQF : 0));
    if (rtc->pic) (void)skr_x64_pic8259_set_irq(rtc->pic, SKR_X64_RTC_IRQ, high);
}

void skr_x64_rtc_init(SkrX64Rtc *rtc) {
    if (!rtc) return;
    /* Preserve the initial BCD calendar of the earlier direct-entry witness. */
    *rtc = (SkrX64Rtc){.ram = {[DOW] = 2, [DOM] = 1, [MONTH] = 1,
        [YEAR] = 0x24, [CENTURY] = 0x20, [A] = 0x26, [B] = MODE24, [D] = 0x80}};
}

void skr_x64_rtc_advance(SkrX64Rtc *rtc, SkrX64Pic8259 *pic, uint64_t ticks) {
    if (!rtc) return;
    rtc->pic = pic;
    uint8_t *r = rtc->ram;
    if ((r[A] & 0x70) != 0x20 || !ticks) { signal_irq(rtc); return; }
    const uint32_t before = rtc->phase;
    const uint32_t phase = before + (uint32_t)(ticks % HZ);
    const uint64_t elapsed = ticks / HZ + phase / HZ;
    rtc->phase = phase % HZ;
    const uint64_t frequency = rate(r[A]);
    if (frequency && (elapsed || before * frequency / HZ != rtc->phase * frequency / HZ))
        r[C] |= PF;
    if (elapsed && !(r[B] & SET)) {
        const unsigned now = time_of_day(r);
        if (now < DAY) {
            const unsigned alarm = next_alarm(r, now);
            if (alarm && elapsed >= alarm) r[C] |= AF;
            const uint64_t end = now + elapsed;
            if (end >= DAY) advance_date(r, end / DAY);
            const unsigned t = (unsigned)(end % DAY);
            r[HOUR] = format_field(HOUR, t / 3600, r[B]);
            r[MINUTE] = encode(t / 60 % 60, r[B]);
            r[SEC] = encode(t % 60, r[B]);
            r[C] |= UF;
        }
    }
    signal_irq(rtc);
}

uint64_t skr_x64_rtc_deadline(const SkrX64Rtc *rtc) {
    if (!rtc) return 0;
    const uint8_t *r = rtc->ram;
    if ((r[C] & IRQF) || (r[A] & 0x70) != 0x20) return 0;
    const uint64_t frequency = rate(r[A]);
    if ((r[B] & PF) && frequency) {
        const uint64_t next = rtc->phase * frequency / HZ + 1;
        return (next * HZ + frequency - 1) / frequency - rtc->phase;
    }
    if ((r[B] & SET) || !(r[B] & (UF | AF))) return 0;
    const unsigned now = time_of_day(r);
    if (now == DAY) return 0;
    const uint64_t seconds = r[B] & UF ? 1 : next_alarm(r, now);
    return seconds ? seconds * HZ - rtc->phase : 0;
}

SkrMachineStatus skr_x64_rtc_port_io(void *context, uint16_t port,
                                    unsigned width, unsigned write, uint32_t *value) {
    if (port != 0x70 && port != 0x71) return SKR_MACHINE_UNMAPPED;
    if (!context || !value || width != 1 || write > 1 || (port == 0x70 && !write))
        return SKR_MACHINE_DEVICE_FAULT;
    SkrX64Rtc *rtc = context;
    if (port == 0x70) {
        rtc->index = (uint8_t)(*value & 127);
        rtc->nmi_disabled = (uint8_t)((*value >> 7) & 1);
        return SKR_MACHINE_OK;
    }
    uint8_t *r = rtc->ram;
    const unsigned i = rtc->index;
    if (!write) {
        *value = r[i];
        if (i == A && (r[A] & 0x70) == 0x20 && !(r[B] & SET) &&
            HZ - rtc->phase <= (HZ * 8u + 32767u) / 32768u)
            *value |= 0x80; /* Eight oscillator periods before the transfer. */
        if (i == C) { r[C] = 0; signal_irq(rtc); }
    } else if (i == A) {
        r[A] = (uint8_t)(*value & 127);
        if ((r[A] & 0x70) != 0x20) rtc->phase = 0;
    } else if (i == B) {
        const uint8_t mode = (uint8_t)*value;
        if ((mode ^ r[B]) & (BINARY | MODE24)) format_change(r, mode);
        r[B] = (uint8_t)((mode & SET) ? mode & ~UF : mode);
        signal_irq(rtc);
    } else if (i != C && i != D) {
        r[i] = (uint8_t)*value;
    }
    return SKR_MACHINE_OK;
}
