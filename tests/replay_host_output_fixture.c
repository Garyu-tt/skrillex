/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Failure injection only. No native display or renderer success is simulated. */
#include "../tools/linux/replay_host_output.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

int replay_host_output_open(ReplayHostOutput *out, const char *options, FILE *log) {
    assert(out && !out->state && !out->egl_display && !out->presenter);
    out->state = malloc(1);
    assert(out->state);
    fprintf(log, "host-output-fixture opened\n");
    /* Return a malformed success to test the runner's ownership check. */
    return !strcmp(options, "missing-display");
}
int replay_host_output_close(ReplayHostOutput *out) {
    assert(out);
    if (out->state) {
        fputs("host-output-fixture closed\n", stderr);
        free(out->state);
    }
    *out = (ReplayHostOutput){0};
    return 1;
}
