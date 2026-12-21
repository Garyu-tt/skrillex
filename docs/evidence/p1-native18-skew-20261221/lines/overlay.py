#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Add interval reads to the private workload without changing any guest operation."""
from pathlib import Path


def insert(text, anchor, before='', after=''):
    if text.count(anchor) != 1:
        raise ValueError('unexpected workload source')
    return text.replace(anchor, before + anchor + after)


def overlay():
    original = Path('workload.c').read_text()
    fixture = Path('diagnostics.inc').read_text()
    fixture = insert(fixture, 'static size_t emitter_calls;', after='''
static size_t request_size;
static const uint8_t *request_code;''')
    fixture = insert(fixture, '    return __real_skr_native_code_execute_machine(code, size, machine, result);',
                     before='    request_size = size; request_code = code;\n')
    Path('lines.inc').write_text(fixture)
    text = original.replace('"diagnostics.inc"', '"lines.inc"')
    text = insert(text, '            const size_t old_emits = emitter_calls;', after='''
            const SkrSyncRanges prev = ranges;
            request_size = 0; request_code = NULL;''')
    text = insert(text, '            COUNT(&pair.result,lookups,1);', after=r'''
            const size_t emitted_now = emitter_calls - old_emits;
            assert(emitted_now <= 1 && ranges.calls == count);
            assert(!ranges.invalid && !ranges.saturated);
            assert(ranges.calls - prev.calls == emitted_now);
            assert(ranges.pe_calls == prev.pe_calls && ranges.large_calls == prev.large_calls);
            assert(ranges.bytes - prev.bytes == request_size);
            assert(request_size <= 4096 && (request_size != 0) == (emitted_now != 0));
            size_t slot_no = 0;
            if (request_size) {
                assert(request_code >= arena && (request_code - arena) % 4096 == 0);
                slot_no = 1 + (size_t)(request_code - arena)/4096;
                assert(slot_no <= SKR_X64_FIXED_CACHE_SLOTS);
            }
            fprintf(stderr, "step %s %d %zu %zu %zu %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
                    name, full, n*r+j, slot_no, request_size,
                    ranges.d_lines-prev.d_lines, ranges.i_lines-prev.i_lines, pair.fetched);''')
    text = insert(text, '    const unsigned long old_sync = count;', after='''
    const SkrSyncRanges prev = ranges;
    const size_t resident_size = slots[index].code_size;''')
    text = insert(text, '    assert(emitter_calls == old_emit && count == old_sync+1);', after=r'''
    assert(ranges.pe_calls == prev.pe_calls + 1 && ranges.pe_bytes == prev.pe_bytes + resident_size);
    assert(ranges.calls == prev.calls + 1 && ranges.bytes == prev.bytes + resident_size);
    fprintf(stderr, "fallback %zu %" PRIu64 " %" PRIu64 "\n", resident_size,
            ranges.d_lines-prev.d_lines, ranges.i_lines-prev.i_lines);''')
    text = insert(text, '    dense_native_boundaries();',
                  before='    const SkrSyncRanges prev = ranges;\n', after=r'''
    assert(ranges.large_calls == prev.large_calls+5 && ranges.large_bytes == prev.large_bytes+5*4112);
    assert(ranges.calls == prev.calls + 6 && ranges.bytes == prev.bytes + 4096 + 5*4112);
    assert(ranges.pe_calls == prev.pe_calls);
    fprintf(stderr, "bounds %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
            ranges.bytes-prev.bytes, ranges.d_lines-prev.d_lines, ranges.i_lines-prev.i_lines);''')
    text = insert(text, '    const Input hot[]', before=r'''    assert(!ranges.invalid && !ranges.saturated && ranges.calls == count);
    fprintf(stderr, "prior %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 "\n",
            ranges.calls, ranges.bytes, ranges.d_lines, ranges.i_lines);
''')
    Path('lines.c').write_text(text)


if __name__ == '__main__':
    overlay()
