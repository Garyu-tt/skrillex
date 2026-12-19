/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Reuse the production guest QueueNotify/PIC fixture and split descriptors. */
#define main raw_regression_main
#include "replay_disk.c"
#undef main

static void setup_compressed(Fixture *f, const char *base, const char *cow,
                              uint64_t bytes, SkrX64RunMode mode) {
    *f = (Fixture){.mode = mode};
    skr_x64_pic8259_init(&f->pic);
    uint32_t mask = 0xffu ^ (1u << REPLAY_DISK_IRQ);
    assert(skr_x64_pic8259_port_io(&f->pic, SKR_X64_PIC8259_MASTER_DATA, 1, 1, &mask)
           == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, 0, f->ram, sizeof f->ram,
                               SKR_MACHINE_READ | SKR_MACHINE_WRITE) == SKR_MACHINE_OK);
    assert(skr_machine_map_ram(&f->machine, CODE, guest, sizeof guest,
                               SKR_MACHINE_READ | SKR_MACHINE_EXECUTE) == SKR_MACHINE_OK);
    assert(replay_disk_attach_compressed(&f->disk, &f->machine, &f->pic,
                                         base, cow, cow ? 1024 * 1024 : 0));
    assert(f->disk.block.size == bytes && f->disk.compressed);
    assert(get(f, REPLAY_DISK_BASE, 4) == SKR_VIRTIO_MMIO_MAGIC);
    assert(get(f, REPLAY_DISK_BASE + 0x100, 4) == bytes / SECTOR);
    uint32_t features = cow ? SKR_VIRTIO_BLOCK_F_FLUSH : SKR_VIRTIO_BLOCK_F_RO;
    assert(get(f, REPLAY_DISK_BASE + 0x10, 4) == features);
    assert((fcntl(f->disk.fd, F_GETFL) & O_ACCMODE) == (cow ? O_RDWR : O_RDONLY));
    negotiate(f, features);
}

static void verify_compressed(const char *base, const char *original,
                               const char *cow, SkrX64RunMode mode) {
    int raw = open(original, O_RDONLY);
    struct stat st;
    assert(raw >= 0 && !fstat(raw, &st) && st.st_size > 2 * REPLAY_COMPRESSED_CHUNK);
    uint64_t bytes = (uint64_t)st.st_size;
    uint8_t expected[2 * SECTOR], payload[sizeof expected];
    uint64_t sector = REPLAY_COMPRESSED_CHUNK / SECTOR - 1;
    assert(pread(raw, expected, sizeof expected, (off_t)(sector * SECTOR)) == (ssize_t)sizeof expected);
    for (size_t i = 0; i < sizeof payload; ++i) payload[i] = (uint8_t)(3 + 17 * i);
    Fixture f;
    setup_compressed(&f, base, NULL, bytes, mode);
    memset(f.ram + DATA, 0x93, sizeof expected);
    submit(&f, IN, sector, sizeof expected, OK, 0);
    assert(!memcmp(f.ram + DATA, expected, sizeof expected));
    submit(&f, OUT, sector, sizeof expected, IOERR, 0);
    submit(&f, FLUSH, 0, 0, UNSUPP, 0);
    assert(!f.disk.written_bytes && !f.disk.flushes && replay_disk_close(&f.disk));

    setup_compressed(&f, base, cow, bytes, mode);
    memcpy(f.ram + DATA, payload, sizeof payload);
    submit(&f, OUT, sector, sizeof payload, OK, 0);
    assert(f.disk.written_bytes == sizeof payload && !f.disk.flushes);
    submit(&f, FLUSH, 0, 0, OK, 0);
    assert(f.disk.flushes == 1);
    memset(f.ram + DATA, 0x93, sizeof payload);
    submit(&f, IN, sector, sizeof payload, OK, 0);
    assert(!memcmp(f.ram + DATA, payload, sizeof payload));
    /* A final one-sector chunk has a full COW slot, but no bytes beyond the
     * advertised logical capacity may become visible to the guest. */
    memcpy(f.ram + DATA, payload, SECTOR);
    submit(&f, OUT, bytes / SECTOR - 1, SECTOR, OK, 0);
    submit(&f, IN, bytes / SECTOR, SECTOR, IOERR, 0);
    submit(&f, OUT, UINT64_MAX, SECTOR, IOERR, 0);
    ReplayCompressedDiskInfo info;
    replay_compressed_disk_info(f.disk.compressed, &info);
    assert(info.dirty_chunks == 3 && info.overlay_bytes <= 1024 * 1024);
    assert(info.overlay_limit == 1024 * 1024);
    assert(replay_disk_close(&f.disk));

    setup_compressed(&f, base, cow, bytes, mode);
    submit(&f, IN, sector, sizeof payload, OK, 0);
    assert(!memcmp(f.ram + DATA, payload, sizeof payload));
    submit(&f, IN, bytes / SECTOR - 1, SECTOR, OK, 0);
    assert(!memcmp(f.ram + DATA, payload, SECTOR));
    negotiate(&f, 0); /* Without FLUSH negotiation the transport writes through. */
    submit(&f, OUT, sector, SECTOR, OK, 0);
    assert(f.disk.flushes == 1);
    assert(replay_disk_close(&f.disk));
    uint8_t unchanged[sizeof expected];
    assert(pread(raw, unchanged, sizeof unchanged, (off_t)(sector * SECTOR)) == (ssize_t)sizeof unchanged);
    assert(!memcmp(unchanged, expected, sizeof expected));
    assert(!close(raw));
}

int main(int argc, char **argv) {
    assert(argc == 4);
    verify_compressed(argv[1], argv[2], argv[3], SKR_X64_RUN_REFERENCE);
    puts("AMD64 -> USIR -> indexed Zstd/COW virtio-blk, split ranges, RO, FLUSH, reopen and PIC: PASS");
    assert(!unlink(argv[3]));
    if (skr_native_code_capability() != SKR_NATIVE_CODE_CAPABILITY_UNAVAILABLE) {
        verify_compressed(argv[1], argv[2], argv[3], SKR_X64_RUN_NATIVE);
        puts("AMD64 -> AArch64 -> indexed Zstd/COW virtio-blk, split ranges, RO, FLUSH, reopen and PIC: PASS");
        assert(!unlink(argv[3]));
    }
    return 0;
}
