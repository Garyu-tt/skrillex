/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "engine.h"
#include "x64_native_fixed_cache.h"
#include <stdlib.h>

#ifdef SKR_CORE_IMAGE
/* The core has no allocator, and only one session can own the arena anyway. */
static SkrX64FixedCacheSession core_session;

static void *engine_begin(void) {
    return skr_x64_fixed_session_begin(&core_session) ? &core_session : NULL;
}
#define engine_release(session) ((void)(session))
#else
static void *engine_begin(void) {
    SkrX64FixedCacheSession *s = calloc(1, sizeof *s);
    if (s && !skr_x64_fixed_session_begin(s)) { free(s); return NULL; }
    return s;
}
#define engine_release(session) free(session)
#endif

static SkrX64RunStatus engine_run(void *session, const SkrMachine *machine,
                                  const SkrX64MmuConfig *paging,
                                  const SkrX64SystemConfig *system,
                                  SkrX64SystemState *state, size_t budget,
                                  SkrX64RunResult *result) {
    /* The guest program stays in the lower canonical half. */
    return skr_x64_fixed_session_run(session, machine, paging, system, 0,
                                     (size_t)(UINT64_C(1) << 47), state, budget, result);
}

static int engine_end(void *session) {
    const int ok = skr_x64_fixed_session_end(session);
    engine_release(session);
    return ok;
}

__attribute__((visibility("default")))
const SkrEngine *skr_engine_entry(void) {
    static const SkrEngine engine = {
        .abi = SKR_ENGINE_ABI,
        .state_size = sizeof(SkrX64SystemState), .result_size = sizeof(SkrX64RunResult),
        .machine_size = sizeof(SkrMachine), .config_size = sizeof(SkrX64SystemConfig),
        .begin = engine_begin, .run = engine_run, .end = engine_end,
        .map_ram = skr_machine_map_ram, .status_name = skr_x64_run_status_name,
    };
    return &engine;
}
