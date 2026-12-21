"""Reproduce the G04 aggregate data from the private G03 and G04 records."""
from pathlib import Path
import argparse
import csv
import hashlib
import io
import json
import subprocess
import sys

HERE = Path(__file__).resolve().parent
PARSER = HERE.parent / 'p1-native11-g03-profile-20261220' / 'runner_slices.py'
G04 = '0f979b36d8c38aeac9a20c76cff81c84022e64b8ef06cc1f9a81f901cb65dba7'
SOURCE = 'd2eba033bad245694cb53f588b66a58ca02943b9f601bbab17e222052b2dae21'


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def verify(g03, g04):
    require(hashlib.sha256(PARSER.read_bytes()).hexdigest() == SOURCE, 'parser')
    require(hashlib.sha256(g04.read_bytes()).hexdigest() == G04, 'G04 SHA-256')
    args = [sys.executable, '-IB', str(PARSER), str(g03), '--g04', str(g04)]
    for name, view in [('compare.json', 'summary'), ('bins.csv', 'bins'), ('proofs.csv', 'proofs')]:
        raw = subprocess.check_output(args + ['--view', view])
        require(raw == (HERE / name).read_bytes(), name)
    check_totals()


def check_totals():
    result = json.loads((HERE / 'compare.json').read_bytes())
    summary = result['g04']
    c = summary['final_counters']
    require(summary['sha256'] == G04 and summary['samples'] == 673, 'sample series')
    require(c['retired'] == 5379814652 and c['calls'] == c['results'] == 667486, 'execution')
    require(c['misses'] == sum(v for k, v in c.items() if k.startswith('miss_')), 'miss classes')
    require(c['emitter_calls'] == c['emit_success'] + c['overflow_retries'], 'emitter')
    require(c['emit_failures'] == 0 and summary['sync_total'] == c['emit_success'], 'sync')
    require(summary['sync_markers'] == c['emit_success'] // 10000, 'markers')
    require(c['lookups'] == c['hit_full'] + c['hit_prefix'] + c['misses'], 'lookups')
    for f, count in [('bins.csv', 19), ('proofs.csv', 51)]:
        rows = list(csv.DictReader(io.StringIO((HERE / f).read_text())))
        require(len(rows) == count and int(rows[0]['start']) == 0, 'coverage')
        require(all(a['end'] == b['start'] for a, b in zip(rows, rows[1:])), 'gap')
        require(all(int(r['end']) - int(r['start']) == int(r['instructions']) > 0
                    for r in rows), 'empty interval')
        for field, key in [('instructions', 'retired'), ('emits', 'emit_success'),
                           ('misses', 'misses'), ('calls', 'calls'), ('lookups', 'lookups')]:
            require(sum(int(r[field]) for r in rows) == c[key], f + ' ' + field)
        require(abs(sum(float(r['seconds']) for r in rows) - c['elapsed_ns']/1e9) <
                len(rows) * 0.00000051, 'clock totals')
    print('G04 totals, 19 instruction intervals and 51 observation intervals passed')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('--logs', nargs=2, type=Path, metavar=('G03', 'G04'))
    opts = cli.parse_args()
    if opts.logs:
        verify(*opts.logs)
    else:
        check_totals()
