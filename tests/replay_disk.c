/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "../tools/linux/replay_disk.h"
#include "skrillex/x64_run.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    DESC = 0x100, AVAIL = 0x200, USED = 0x300, REQUEST = 0x400, STATUS = REQUEST + 16,
    DATA = 0x500, CODE = 0x2000, QUEUE_SIZE = 8, SECTOR = SKR_VIRTIO_BLOCK_SECTOR_SIZE,
    IN = 0, OUT = 1, FLUSH = 4, NEXT = 1, WRITE = 2, OK = 0, IOERR = 1, UNSUPP = 2
};

typedef struct Fixture {
    SkrMachine machine;
    SkrX64Pic8259 pic;
    ReplayDisk disk;
    uint8_t ram[4096];
    unsigned completed;
    SkrX64RunMode mode;
} Fixture;

static uint8_t guest[] = {
    0x89, 0x0e,             /* mov [rsi], ecx        request type */
    0x4c, 0x89, 0x46, 0x08, /* mov [rsi+8], r8       sector */
    0x89, 0x3a,             /* mov [rdx], edi        publish flags + idx */
    0x89, 0x43, 0x50,       /* mov [rbx+50h], eax    QueueNotify */
    0x8b, 0x4b, 0x60,       /* mov ecx, [rbx+60h]    interrupt status */
    0x8b, 0x46, 0x10,       /* mov eax, [rsi+10h]    request status */
    0xc3
};

static void put(Fixture *f, uint64_t address, unsigned width, uint64_t value) {
    assert(skr_machine_write_le(&f->machine, address, width, value) == SKR_MACHINE_OK);
}

static uint64_t get(Fixture *f, uint64_t address, unsigned width) {
    uint64_t result;
    assert(skr_machine_read_le(&f->machine, address, width, &result) == SKR_MACHINE_OK);
    return result;
}

static void reg(Fixture *f, unsigned offset, uint32_t value) {
    put(f, REPLAY_DISK_BASE + offset, 4, value);
}

static void negotiate(Fixture *f, uint32_t features) {
    reg(f, 0x70, 0);
    assert(!(f->pic.line_level & (1u << REPLAY_DISK_IRQ)));
    reg(f, 0x70, 1);
    reg(f, 0x70, 3);
    reg(f, 0x24, 1);
    reg(f, 0x20, 1);
    reg(f, 0x24, 0);
    reg(f, 0x20, features);
    reg(f, 0x70, 11);
    assert(get(f, REPLAY_DISK_BASE + 0x70, 4) == 11);
    reg(f, 0x38, QUEUE_SIZE);
    reg(f, 0x80, DESC);
    reg(f, 0x90, AVAIL);
    reg(f, 0xa0, USED);
    put(f, AVAIL, 4, 0);
    reg(f, 0x44, 1);
    reg(f, 0x70, 15);
    f->completed = 0;
}

static void setup(Fixture *f, const char *path, int writable, SkrX64RunMode mode) {
    *f = (Fixture){.mode = mode};
    skr_x64_pic8259_init(&f->pic);
    uint32_t mask = 0xffu ^ (1u << REPLAY_DISK_IRQ);
    assert(skr_x64_pic8259_port_io(&f->pic, SKR_X64_PIC8259_MASTER_DATA, 1, 1, &mask)
           == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, 0, f->ram, sizeof f->ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, CODE, guest, sizeof guest,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(replay_disk_attach(&f->disk, &f->machine, &f->pic, path, writable));
    assert(get(f, REPLAY_DISK_BASE, 4) == SKR_VIRTIO_MMIO_MAGIC);
    assert(get(f, REPLAY_DISK_BASE + 0x100, 4) == 2);
    uint32_t features = writable ? SKR_VIRTIO_BLOCK_F_FLUSH : SKR_VIRTIO_BLOCK_F_RO;
    assert(get(f, REPLAY_DISK_BASE + 0x10, 4) == features);
    negotiate(f, features);
}

static void descriptor(Fixture *f, unsigned i, unsigned address, unsigned length,
                       unsigned flags) {
    unsigned at = DESC + 16 * i;
    put(f, at, 8, address);
    put(f, at + 8, 4, length);
    put(f, at + 12, 2, flags);
    put(f, at + 14, 2, i + 1);
}

static void submit(Fixture *f, unsigned type, uint64_t sector, unsigned length,
                   unsigned expected, int suppress) {
    /* Both the request header and the data span cross descriptor boundaries. */
    descriptor(f, 0, REQUEST, 7, NEXT);
    descriptor(f, 1, REQUEST + 7, 9, NEXT);
    unsigned tail = 2;
    if (length) {
        unsigned flags = NEXT | (type == IN ? WRITE : 0);
        assert(length > 123);
        descriptor(f, tail++, DATA, 123, flags);
        descriptor(f, tail++, DATA + 123, length - 123, flags);
    }
    descriptor(f, tail, STATUS, 1, WRITE);
    put(f, STATUS, 4, 0xff);
    unsigned slot = f->completed++ % QUEUE_SIZE;
    put(f, AVAIL + 4 + 2 * slot, 2, 0);
    uint64_t registers[16] = {
        [1] = type, [2] = AVAIL, [3] = REPLAY_DISK_BASE, [6] = REQUEST,
        [7] = (f->completed << 16) | (unsigned)suppress, [8] = sector
    };
    SkrX64RunResult r;
    assert(skr_x64_run_machine_io(&f->machine, CODE, sizeof guest, CODE, registers, 32, f->mode,
                                   &r) == SKR_X64_RUN_OK);
    assert(r.mmio_accesses == 2 && r.machine.registers[0] == expected);
    if (f->mode == SKR_X64_RUN_NATIVE) assert(r.native_blocks);
    assert(get(f, USED + 2, 2) == f->completed);
    unsigned used = type != IN ? 1 : expected == OK ? length + 1 : 0;
    assert(get(f, USED + 8 + 8 * slot, 4) == used);
    assert(r.machine.registers[1] == (uint64_t)!suppress);
    assert(!!(f->pic.line_level & (1u << REPLAY_DISK_IRQ)) == !suppress);
    uint8_t vector;
    assert(skr_x64_pic8259_peek(&f->pic, &vector) == !suppress);
    if (!suppress) {
        assert(vector == 8 + REPLAY_DISK_IRQ);
        assert(skr_x64_pic8259_accept(&f->pic, vector));
        reg(f, 0x64, 1);
        assert(!(f->pic.line_level & (1u << REPLAY_DISK_IRQ)));
        uint32_t eoi = 0x20;
        assert(skr_x64_pic8259_port_io(&f->pic, SKR_X64_PIC8259_MASTER_COMMAND,
                                      1, 1, &eoi) == SKR_MACHINE_OK);
        assert(!skr_x64_pic8259_peek(&f->pic, &vector));
    }
}

static void verify(const char *path, SkrX64RunMode mode) {
    Fixture f;
    uint8_t payload[SECTOR];
    for (size_t i = 0; i < sizeof payload; ++i) payload[i] = (uint8_t)(i * 17 + mode);
    setup(&f, path, 1, mode);
    Fixture second = {0};
    assert(!replay_disk_attach(&second.disk, &second.machine, &second.pic, path, 0));
    memcpy(f.ram + DATA, payload, sizeof payload);
    submit(&f, OUT, 1, SECTOR, OK, 0);
    assert(f.disk.written_bytes == SECTOR && !f.disk.flushes);
    submit(&f, FLUSH, 0, 0, OK, 0);
    assert(f.disk.flushes == 1);
    memset(f.ram + DATA, 0x93, 2 * SECTOR);
    submit(&f, OUT, 2, SECTOR, IOERR, 0);
    submit(&f, OUT, UINT64_MAX, SECTOR, IOERR, 0);
    submit(&f, OUT, 1, 2 * SECTOR, IOERR, 0);
    submit(&f, OUT, 0, SECTOR - 1, IOERR, 0);
    submit(&f, FLUSH, 0, SECTOR, IOERR, 0);
    submit(&f, IN, 2, SECTOR, IOERR, 0);
    submit(&f, IN, UINT64_MAX, SECTOR, IOERR, 1);
    assert(f.disk.written_bytes == SECTOR && !f.disk.read_bytes && f.disk.flushes == 1);
    for (unsigned i = 0; i < SECTOR; ++i) assert(f.ram[DATA + i] == 0x93);
    negotiate(&f, 0); /* Driver declined FLUSH. Each write must be durable. */
    submit(&f, FLUSH, 0, 0, UNSUPP, 0);
    memset(f.ram + DATA, 0, SECTOR);
    submit(&f, OUT, 0, SECTOR, OK, 0);
    assert(f.disk.flushes == 2);
    assert(replay_disk_close(&f.disk));

    uint8_t raw[2 * SECTOR];
    int fd = open(path, O_RDONLY);
    assert(fd >= 0 && read(fd, raw, sizeof raw) == (ssize_t)sizeof raw);
    assert(read(fd, raw, 1) == 0 && !close(fd));
    for (unsigned i = 0; i < SECTOR; ++i) assert(!raw[i]);
    assert(!memcmp(raw + SECTOR, payload, SECTOR));

    setup(&f, path, 0, mode);
    assert((fcntl(f.disk.fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    submit(&f, OUT, 1, SECTOR, IOERR, 0);
    submit(&f, FLUSH, 0, 0, UNSUPP, 0);
    memset(f.ram + DATA, 0xff, 2 * SECTOR);
    submit(&f, IN, 0, 2 * SECTOR, OK, 0);
    assert(f.disk.read_bytes == 2 * SECTOR && !f.disk.written_bytes && !f.disk.flushes);
    for (unsigned i = 0; i < SECTOR; ++i) assert(!f.ram[DATA + i]);
    assert(!memcmp(f.ram + DATA + SECTOR, payload, sizeof payload));
    assert(replay_disk_close(&f.disk));
}

/* A truncated backing file must yield IOERR and must never be silently
 * extended by a subsequent request using the old advertised capacity. */
static void short_image(const char *path) {
    Fixture f;
    setup(&f, path, 1, SKR_X64_RUN_REFERENCE);
    assert(!ftruncate(f.disk.fd, SECTOR + 17));
    memset(f.ram + DATA, 0x5b, SECTOR);
    uint8_t header[16] = {[8] = 1}, status = 0xff;
    SkrVirtioSplitSegment segments[] = {
        {.readable = header, .length = sizeof header},
        {.writable = f.ram + DATA, .length = SECTOR, .device_writable = 1},
        {.writable = &status, .length = 1, .device_writable = 1}
    };
    uint32_t used = UINT32_MAX;
    assert(skr_virtio_block_request(&f.disk.block, segments, 3, &used)
           == SKR_VIRTIO_SPLIT_COMPLETE);
    assert(status == IOERR && used == 17 && f.disk.read_bytes == 17);
    for (unsigned i = 17; i < SECTOR; ++i) assert(f.ram[DATA + i] == 0x5b);
    submit(&f, OUT, 1, SECTOR, IOERR, 0);
    assert(!f.disk.written_bytes && replay_disk_close(&f.disk));
    struct stat st;
    assert(!stat(path, &st) && st.st_size == SECTOR + 17);
}

int main(void) {
    char directory[] = "/tmp/skrillex-raw-XXXXXX";
    assert(mkdtemp(directory));
    char path[80], alias[80];
    snprintf(path, sizeof path, "%s/guest.raw", directory);
    snprintf(alias, sizeof alias, "%s/alias", directory);
    Fixture f = {0};
    assert(!replay_disk_attach(&f.disk, &f.machine, &f.pic, directory, 1));
    assert(!replay_disk_attach(&f.disk, &f.machine, &f.pic, path, 1));
    int fd = open(path, O_CREAT | O_EXCL | O_RDWR, 0600);
    assert(fd >= 0);
    assert(!replay_disk_attach(&f.disk, &f.machine, &f.pic, path, 0));
    assert(!ftruncate(fd, SECTOR - 1));
    assert(!replay_disk_attach(&f.disk, &f.machine, &f.pic, path, 1));
    assert(!ftruncate(fd, 2 * SECTOR) && !close(fd));
    assert(!symlink(path, alias));
    assert(!replay_disk_attach(&f.disk, &f.machine, &f.pic, alias, 1));
    assert(!unlink(alias) && !mkfifo(alias, 0600));
    assert(!replay_disk_attach(&f.disk, &f.machine, &f.pic, alias, 0));
    assert(!unlink(alias) && !f.machine.region_count && replay_disk_close(&f.disk));
    /* The lock must follow the inode, not its pathname. Multiple readers
     * can coexist, but neither alias can acquire a writer until all readers
     * have released their descriptors. A failed attach must leave no mapping. */
    assert(!link(path, alias));
    Fixture reader1 = {0}, reader2 = {0}, writer = {0};
    assert(replay_disk_attach(&reader1.disk, &reader1.machine, &reader1.pic, path, 0));
    assert(replay_disk_attach(&reader2.disk, &reader2.machine, &reader2.pic, alias, 0));
    assert(!replay_disk_attach(&writer.disk, &writer.machine, &writer.pic, alias, 1));
    assert(!writer.machine.region_count);
    assert(replay_disk_close(&reader1.disk));
    assert(!replay_disk_attach(&writer.disk, &writer.machine, &writer.pic, path, 1));
    assert(!writer.machine.region_count);
    assert(replay_disk_close(&reader2.disk));
    assert(replay_disk_attach(&writer.disk, &writer.machine, &writer.pic, alias, 1));
    Fixture refused = {0};
    assert(!replay_disk_attach(&refused.disk, &refused.machine, &refused.pic, path, 0));
    assert(!refused.machine.region_count);
    assert(replay_disk_close(&writer.disk));
    assert(replay_disk_attach(&refused.disk, &refused.machine, &refused.pic, path, 0));
    assert(replay_disk_close(&refused.disk));
    assert(!unlink(alias));
    verify(path, SKR_X64_RUN_REFERENCE);
    puts("AMD64 -> USIR -> RAW virtio-blk OUT/FLUSH/reopen/IN, PIC, RO and bounds: PASS");
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify(path, SKR_X64_RUN_NATIVE);
        puts("AMD64 -> AArch64 -> RAW virtio-blk OUT/FLUSH/reopen/IN, PIC, RO and bounds: PASS");
    }
    short_image(path);
    assert(!unlink(path) && !rmdir(directory));
    return 0;
}
