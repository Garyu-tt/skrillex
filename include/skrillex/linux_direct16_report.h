/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SKRILLEX_LINUX_DIRECT16_REPORT_H
#define SKRILLEX_LINUX_DIRECT16_REPORT_H

#include "skrillex/linux_direct16.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Initialize the native report from a validated layout and the decoded
 * inputs used to build it. The runtime owns the storage, MMU, stack and
 * execution observations. Finalize again after recording those fields.
 * Returns 1 on success. Failure leaves the destination unchanged.
 */
int skr_linux_direct16_report_init(SkrLinuxDirect16Report *report,
                                   const SkrLinuxDirect16Inputs *inputs,
                                   const SkrLinuxDirect16Layout *layout,
                                   uint32_t status);

#ifdef __cplusplus
}
#endif

#endif
