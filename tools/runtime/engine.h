/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The boundary between the process runtime and the translator. Everything that
 * changes while the translator is being worked on lives behind it, so it can be
 * a shared object that is reloaded under a running guest program. */
#ifndef SKR_RUNTIME_ENGINE_H
#define SKR_RUNTIME_ENGINE_H

#include "skrillex/x64_run.h"

#define SKR_ENGINE_ABI 1u

typedef struct SkrEngine {
    uint32_t abi;
    uint32_t state_size, result_size, machine_size, config_size;
    void *(*begin)(void); /* a translation session; NULL on failure */
    SkrX64RunStatus (*run)(void *session, const SkrMachine *machine,
                           const SkrX64MmuConfig *paging,
                           const SkrX64SystemConfig *system,
                           SkrX64SystemState *state, size_t budget,
                           SkrX64RunResult *result);
    int (*end)(void *session);
    SkrMachineStatus (*map_ram)(SkrMachine *machine, uint64_t base,
                                uint8_t *bytes, size_t size, unsigned permissions);
    const char *(*status_name)(SkrX64RunStatus status);
} SkrEngine;

typedef const SkrEngine *(*SkrEngineEntry)(void);
const SkrEngine *skr_engine_entry(void);

#endif
