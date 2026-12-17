/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_TEST_LD16_STORAGE_PEER_H
#define SKR_TEST_LD16_STORAGE_PEER_H

/* Test-only pipes connect independent processes. Each frame carries one
 * header and a fixed-size payload. Never send stale bytes from a bounce. */
static int exchange(void *unused, const uint8_t request[64], uint8_t reply[64],
                    uint8_t *bounce, size_t capacity) {
    (void)unused;
    static const uint8_t zeros[SKR_LD16_BOUNCE_BYTES];
    const uint32_t op = skr_linux_direct16_load_le32(request + 20);
    size_t count = skr_linux_direct16_load_le32(request + 40);
    size_t sector = skr_linux_direct16_load_le32(request + 44);
    if (capacity != sizeof zeros || !sector || count > capacity / sector) return 0;
    size_t send = op == 2 ? count * sector : 0;
    return fwrite(request, 1, 64, stdout) == 64 &&
           fwrite(bounce, 1, send, stdout) == send &&
           fwrite(zeros, 1, capacity - send, stdout) == capacity - send &&
           !fflush(stdout) && fread(reply, 1, 64, stdin) == 64 &&
           fread(bounce, 1, capacity, stdin) == capacity;
}
#endif
