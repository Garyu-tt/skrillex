/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "replay_rng_seed.h"
#include "skrillex/linux_bzimage.h"

#include <errno.h>
#include <string.h>
#include <sys/random.h>

enum {
    BOOT_PROTOCOL = 0x206, SETUP_DATA = 0x250, KERNEL_INFO = 0x268,
    E820_COUNT = 0x1e8, E820_TABLE = 0x2d0, E820_BYTES = 20,
    SETUP_RNG_SEED = 9, KERNEL_INFO_BYTES = 16, PAGE_BYTES = 4096
};

static uint64_t le(const uint8_t *p, unsigned n) {
    uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i) v |= (uint64_t)p[i] << (i * 8);
    return v;
}

static void put(uint8_t *p, uint64_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) p[i] = (uint8_t)(v >> (i * 8));
}

static int overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m) {
    return n && m && (a <= b ? b - a < n : a - b < m);
}

static int host_range(const void *p, size_t size) {
    return p && size && size - 1 <= UINTPTR_MAX - (uintptr_t)p;
}

static int aliases(const void *a, size_t n, const void *b, size_t m) {
    return overlap((uintptr_t)a, n, (uintptr_t)b, m);
}

static void erase(uint8_t *p) {
    volatile uint8_t *v = p;
    for (size_t i = 0; i < REPLAY_RNG_SEED_BYTES; ++i) v[i] = 0;
}

ssize_t replay_rng_seed_host(void *context, void *bytes, size_t size,
                             unsigned flags) {
    (void)context;
    return getrandom(bytes, size, flags);
}

/* RAM-only resolution must not perform pointer arithmetic on a wrapping
 * backing. Also keep the host scratch outside all guest mappings, including
 * aliases whose guest addresses are unrelated to the destination record. */
static int private_scratch(const SkrMachine *m, const uint8_t *image, size_t size,
                            const ReplayRngSeedLayout *l, const uint8_t *scratch) {
    if (!host_range(scratch, REPLAY_RNG_SEED_BYTES) || !m ||
        m->region_count > SKR_MACHINE_MAX_REGIONS || !l ||
        !host_range(image, size) || !l->occupied ||
        !l->occupied_count || l->occupied_count > REPLAY_RNG_SEED_MAX_OCCUPIED)
        return 0;
    const size_t range_bytes = l->occupied_count * sizeof *l->occupied;
    if (!host_range(l->occupied, range_bytes) ||
        aliases(scratch, REPLAY_RNG_SEED_BYTES, image, size) ||
        aliases(scratch, REPLAY_RNG_SEED_BYTES, m, sizeof *m) ||
        aliases(scratch, REPLAY_RNG_SEED_BYTES, l, sizeof *l) ||
        aliases(scratch, REPLAY_RNG_SEED_BYTES, l->occupied, range_bytes)) return 0;
    for (size_t i = 0; i < m->region_count; ++i) {
        const SkrMachineRegion *r = &m->regions[i];
        if (r->last < r->base || r->last - r->base == UINT64_MAX ||
            r->last - r->base + 1 > SIZE_MAX) return 0;
        const size_t n = (size_t)(r->last - r->base + 1);
        if (r->ram && (!host_range(r->ram, n) ||
            aliases(scratch, REPLAY_RNG_SEED_BYTES, r->ram, n))) return 0;
    }
    return 1;
}

static int e820_covers_record(const uint8_t *boot, uint64_t address) {
    const unsigned count = boot[E820_COUNT];
    if (!count || count > SKR_LINUX_E820_MAX_ENTRIES) return 0;
    uint64_t previous_end = 0;
    int covered = 0;
    for (unsigned i = 0; i < count; ++i) {
        const uint8_t *e = boot + E820_TABLE + i * E820_BYTES;
        const uint64_t base = le(e, 8), n = le(e + 8, 8), type = le(e + 16, 4);
        if (!n || n > UINT64_MAX - base || base < previous_end ||
            (type != SKR_LINUX_E820_RAM && type != SKR_LINUX_E820_RESERVED)) return 0;
        previous_end = base + n;
        if (base <= address && previous_end >= address + REPLAY_RNG_SEED_RECORD_BYTES)
            covered = 1;
    }
    return covered;
}

static int unique_ram_span(const SkrMachine *m, uint64_t address, size_t size,
                            const uint8_t *bytes) {
    for (size_t i = 0; i < m->region_count; ++i) {
        const SkrMachineRegion *r = &m->regions[i];
        if (!r->ram) continue;
        const size_t n = (size_t)(r->last - r->base + 1);
        if (!aliases(bytes, size, r->ram, n)) continue;
        if (address < r->base || address > r->last ||
            size - 1 > r->last - address ||
            bytes != r->ram + (size_t)(address - r->base)) return 0;
    }
    return 1;
}

int replay_rng_seed_install(SkrMachine *m, const uint8_t *image, size_t size,
                             const ReplayRngSeedLayout *l,
                             uint8_t scratch[REPLAY_RNG_SEED_BYTES],
                             ReplayRngSeedRead read, void *context) {
    /* Invalid alias cannot be erased without changing guest/source metadata. */
    if (!private_scratch(m, image, size, l, scratch)) { errno = EINVAL; return 0; }
    int ok = 0, error = EINVAL;
    SkrLinuxBzImage info;
    const uint8_t *boot_read, *record_read;
    uint8_t *boot, *record;
    if (!read || skr_linux_bzimage_inspect_header(image, size, size, &info) !=
            SKR_LINUX_BZIMAGE_OK) goto out;
    error = ENOTSUP;
    if (info.protocol_version < 0x020f) goto out;
    const uint64_t offset = le(image + KERNEL_INFO, 4);
    if (!offset || offset > info.protected_size ||
        info.protected_size - offset < KERNEL_INFO_BYTES) goto out;
    const uint8_t *ki = image + info.protected_offset + (size_t)offset;
    const uint64_t fixed_size = le(ki + 4, 4), total_size = le(ki + 8, 4);
    /* SETUP_TYPE_MAX includes SETUP_INDIRECT (bit 31), even in older kernels
     * which do not recognize type 9. Compare the ordinary type separately. */
    if (memcmp(ki, "LToP", 4) || fixed_size < KERNEL_INFO_BYTES ||
        total_size < fixed_size || total_size > info.protected_size - offset ||
        (le(ki + 12, 4) & UINT32_C(0x7fffffff)) < SETUP_RNG_SEED) goto out;
    error = EINVAL;
    if (!l->boot_params || l->boot_params % PAGE_BYTES ||
        l->boot_params > UINT64_C(0x100000000) - SKR_LINUX_BOOT_PARAMS_BYTES ||
        !l->record_address || l->record_address % 8 ||
        l->record_address > UINT64_C(0x100000000) - REPLAY_RNG_SEED_RECORD_BYTES ||
        overlap(l->boot_params, SKR_LINUX_BOOT_PARAMS_BYTES,
                l->record_address, REPLAY_RNG_SEED_RECORD_BYTES) ||
        skr_machine_ram_span(m, l->boot_params, SKR_LINUX_BOOT_PARAMS_BYTES,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE, &boot_read) != SKR_MACHINE_OK ||
        skr_machine_ram_span(m, l->record_address, REPLAY_RNG_SEED_RECORD_BYTES,
            SKR_MACHINE_READ | SKR_MACHINE_WRITE, &record_read) != SKR_MACHINE_OK)
        goto out;
    /* Both spans were resolved without MMIO. This second lookup cannot fail
     * with the serialized machine; preserve the same permissions explicitly. */
    if (skr_machine_ram_write_span(m, l->boot_params, SKR_LINUX_BOOT_PARAMS_BYTES, &boot) !=
            SKR_MACHINE_OK || skr_machine_ram_write_span(m, l->record_address,
            REPLAY_RNG_SEED_RECORD_BYTES, &record) != SKR_MACHINE_OK) goto out;
    if (memcmp(boot + 0x202, "HdrS", 4) || le(boot + 0x1fe, 2) != 0xaa55 ||
        le(boot + BOOT_PROTOCOL, 2) != info.protocol_version ||
        le(boot + SETUP_DATA, 8) || !e820_covers_record(boot, l->record_address) ||
        !unique_ram_span(m, l->boot_params, SKR_LINUX_BOOT_PARAMS_BYTES, boot) ||
        !unique_ram_span(m, l->record_address, REPLAY_RNG_SEED_RECORD_BYTES, record) ||
        aliases(boot, SKR_LINUX_BOOT_PARAMS_BYTES, record, REPLAY_RNG_SEED_RECORD_BYTES))
        goto out;
    const void *inputs[] = {image, m, l, l->occupied};
    const size_t lengths[] = {size, sizeof *m, sizeof *l,
                             l->occupied_count * sizeof *l->occupied};
    for (size_t i = 0; i < sizeof inputs / sizeof inputs[0]; ++i)
        if (aliases(boot, SKR_LINUX_BOOT_PARAMS_BYTES, inputs[i], lengths[i]) ||
            aliases(record, REPLAY_RNG_SEED_RECORD_BYTES, inputs[i], lengths[i])) goto out;
    for (size_t i = 0; i < l->occupied_count; ++i) {
        const ReplayRngSeedRange *r = &l->occupied[i];
        const uint8_t *p;
        if (!r->bytes || r->bytes > UINT64_MAX - r->base || r->bytes > SIZE_MAX ||
            overlap(l->record_address, REPLAY_RNG_SEED_RECORD_BYTES, r->base, r->bytes) ||
            skr_machine_ram_span(m, r->base, (size_t)r->bytes, SKR_MACHINE_READ, &p) !=
                SKR_MACHINE_OK || aliases(record, REPLAY_RNG_SEED_RECORD_BYTES,
                                          p, (size_t)r->bytes)) goto out;
    }
    /* All fallible guest/source checks precede the entropy request. Short
     * reads are accumulated; interruptions are bounded; unavailable host
     * entropy fails closed without publishing or substituting any bytes. */
    size_t have = 0;
    for (unsigned calls = 0; have < REPLAY_RNG_SEED_BYTES; ++calls) {
        if (calls == REPLAY_RNG_SEED_MAX_READS) { error = EINTR; goto out; }
        errno = 0;
        ssize_t n = read(context, scratch + have, REPLAY_RNG_SEED_BYTES - have,
                         GRND_NONBLOCK);
        if (n < 0) {
            error = errno ? errno : EIO;
            if (error == EINTR) continue;
            goto out;
        }
        if (!n || (size_t)n > REPLAY_RNG_SEED_BYTES - have) { error = EIO; goto out; }
        have += (size_t)n;
    }
    put(record, 0, 8);
    put(record + 8, SETUP_RNG_SEED, 4);
    put(record + 12, REPLAY_RNG_SEED_BYTES, 4);
    memcpy(record + 16, scratch, REPLAY_RNG_SEED_BYTES);
    erase(scratch);
    put(boot + SETUP_DATA, l->record_address, 8);
    ok = 1;
out:
    erase(scratch);
    if (!ok) errno = error;
    return ok;
}
