/* SPDX-License-Identifier: GPL-3.0-or-later */
/* This file is linked only into the explicitly named test runner. */
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

ssize_t getrandom(void *bytes, size_t size, unsigned flags) {
    static const unsigned char public_fixture[] = "PUBLIC-TEST-SEED-NEVER-ENTROPY!!";
    _Static_assert(sizeof public_fixture - 1 == 32, "public fixture has exactly 32 bytes");
    static size_t have;
    assert(flags == GRND_NONBLOCK && size && size <= sizeof public_fixture - 1 - have);
    const char *mode = getenv("REPLAY_RNG_SEED_TEST");
    if (!mode || !strcmp(mode, "fail")) { errno = EAGAIN; return -1; }
    assert(!strcmp(mode, "partial"));
    if (size > 5) size = 5;
    memcpy(bytes, public_fixture + have, size);
    have += size;
    return (ssize_t)size;
}
