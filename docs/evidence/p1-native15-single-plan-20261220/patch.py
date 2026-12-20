# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a test-only emission and sync probe from pinned Native15 C sources."""
from pathlib import Path
import hashlib

SEALS = {
    'source/aarch64_emit.c':'cbc2a4144418c70833f876d34bd10e8608e79a99215da23c00c8c35a02e81a27',
    'source/x64_native_fixed_cache_dense.h':'f4af67d6cd9e2ceb315183a2d045866b2c3fab64b47c955c49fc4d00c3d615db',
    'source/x64_run.c':'e1270b78455c0f5c6b402fc6fc6be221bf76fec6d0c57a6394dfc8a2de165223',
    'tools/linux/replay.c':'583dd05edcc57d7d305783a909101acdc1c196ce76474ea54cc0db47a2bd940c',
    'tests/x64_native_fixed_cache_arena.c':'daacdf9f9e322f6462b3188a318a4e2f3e5647d0c4f0c1e5361ec4ac4e7469df',
    'source/linux_direct_sha256.h':'c87d41c903e1661d074cf09866b9bacf0a4b27f9749e2ffe3c2a1d688117e4c7',
}

def need(ok, what):
    if not ok:
        raise ValueError(what)

def once(src, before, after):
    need(src.count(before)==1, 'source pattern')
    return src.replace(before,after)

def generate(root, out, planned):
    sources = {}
    for key, wanted in SEALS.items():
        data = (root/key).read_bytes()
        need(hashlib.sha256(data).hexdigest()==wanted, key)
        sources[key] = data.decode('ascii')
    emit, dense, run, replay, adapter, _ = sources
    a = sources[emit]
    d = sources[dense]
    header = """SkrAarch64EmitStatus skr_plan_probe(
    const UsirProgram *program, uint8_t *output, size_t output_capacity,
    SkrAarch64EmitResult *result, uint8_t *reserve, size_t capacity,
    uint8_t **chosen)"""
    public = """SkrAarch64EmitStatus skr_aarch64_emit_machine(
    const UsirProgram *program, uint8_t *output, size_t output_capacity,
    SkrAarch64EmitResult *result) {"""
    a = once(a, public, "unsigned long probe_preflights, probe_ops;\n"+public)
    a = once(a, "    MachinePlan plan;\n    SkrAarch64EmitStatus status =",
             "    ++probe_preflights;\n    probe_ops += program->instruction_count;\n"
             "    MachinePlan plan;\n    SkrAarch64EmitStatus status =")
    if planned:
        a = once(a, public, header+" {")
        a = once(a, "    if (output_capacity < result->code_size)\n        return fail_emit(result, SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, SIZE_MAX,\n                         USIR_OP_INVALID,\n                         \"stateful AArch64 output buffer is too small\");",
                 """    if (output_capacity < result->code_size) {
        if (!reserve || !chosen || capacity < result->code_size)
            return fail_emit(result, SKR_AARCH64_EMIT_OUTPUT_TOO_SMALL, SIZE_MAX,
                             USIR_OP_INVALID,
                             "stateful AArch64 output buffer is too small");
        output = reserve;
        *chosen = reserve;
    }""")
        a += '\n' + public + """
    return skr_plan_probe(program, output, output_capacity, result, NULL, 0, NULL);
}
"""
        d = once(d, "/* OUTPUT_TOO_SMALL is a preflight result:", header+";\n/* Test variant. OUTPUT_TOO_SMALL is a preflight result:")
        lo = d.index("    SkrAarch64EmitStatus status = skr_aarch64_emit_machine(")
        hi = d.index("\n}",lo)
        d = d[:lo] + """    return skr_plan_probe(program, *code, SKR_X64_FIXED_CACHE_SLOT_BYTES,
                          result, arena + SKR_X64_DENSE_OVERFLOW_OFFSET,
                          SKR_X64_DENSE_OVERFLOW_BYTES, code);""" + d[hi:]
    # Both arms have a private row tag. No use of the v2 observer or claims
    # about the old overflow_retries partition in a single-plan build.
    r = once(sources[replay], 'fixed-cache-stats version=2', 'plan-cache-probe version=1')
    s = once(sources[adapter], 'static unsigned long count;', '''static unsigned long count;
#include "linux_direct_sha256.h"
extern unsigned long probe_preflights, probe_ops;
static Sha256 sequence;
static uint64_t sync_bytes, oversized, oversized_bytes;''')
    s = once(s, '    __builtin___clear_cache', '''    if (!count) sha256_init(&sequence);
    const uint64_t entry[2] = {(uint64_t)(code-arena), size};
    sha256_update(&sequence, (const uint8_t *)entry, sizeof entry);
    sha256_update(&sequence, code, size);
    sync_bytes += size;
    if (size > 4096) {
        ++oversized;
        oversized_bytes += size;
    }
    __builtin___clear_cache''')
    s = once(s, '    fprintf(stderr, "native replay total', r'''    (void)sha256;
    if (count) {
        uint32_t words[8];
        sha256_finish(&sequence, words);
        fprintf(stderr, "plan-check preflights=%lu ops=%lu bytes=%lu large=%lu large_bytes=%lu digest=",
                probe_preflights, probe_ops, (unsigned long)sync_bytes,
                (unsigned long)oversized, (unsigned long)oversized_bytes);
        for (size_t i=0; i<8; ++i) fprintf(stderr, "%08x", words[i]);
        fputc('\n', stderr);
    }
    fprintf(stderr, "native replay total''')
    out.mkdir(mode=0o700)
    result = {}
    for key, text in [(emit,a), (dense,d), (run,sources[run]), (replay,r), (adapter,s)]:
        path = out/Path(key).name
        with path.open('xb') as f:
            f.write(text.encode('ascii'))
        if key.endswith('.c'):
            result[key] = path
    return result
