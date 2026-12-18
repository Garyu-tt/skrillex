/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKR_REPLAY_HOST_OUTPUT_H
#define SKR_REPLAY_HOST_OUTPUT_H
#include <stdio.h>

struct SkrVirglPresenter;
/* Optional link-time embedding interface. The platform owns this state and
 * the initialized native display. Neither a physical platform nor a window
 * system is selected implicitly by the portable runner. */
typedef struct ReplayHostOutput {
    void *state;
    void *egl_display;
    const struct SkrVirglPresenter *presenter;
} ReplayHostOutput;

/* Implemented by the embedding host, e.g. Exoboot's native output backend.
 * Options are explicitly supplied by --gpu-output=TEXT and are host-defined.
 * On success, both display and complete presenter must be valid. No guest
 * driver is involved in opening the native backend. Always close, including
 * on failure; close is idempotent. The caller destroys VirGL and its borrowed
 * provider before the native owner. log is caller-owned and outlives close. */
int replay_host_output_open(ReplayHostOutput *, const char *options, FILE *log);
int replay_host_output_close(ReplayHostOutput *);
#endif
