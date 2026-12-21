#!/usr/bin/env python3
"""In-memory consistency and negative tests. Never writes or replays guest code."""
import hashlib
from pathlib import Path
import re
import sys

from runner_slices import G03, compare, edges, parse, proofs, require, windows


path = Path(sys.argv[1])
raw = path.read_bytes()
require(hashlib.sha256(raw).hexdigest() == G03, 'wrong input')
rows, _ = parse(raw)
require(len(rows) == 1519 and len(proofs(path, raw, rows)) == 44, 'samples')
for table in (windows(rows, edges(rows)), proofs(path, raw, rows),
              windows(rows, [(i, i) for i in range(len(rows))])):
    require(sum(s['emits'] for s in table) == 1086622803, 'emit total')
    require(sum(s['instructions'] for s in table) == 6075648321, 'retire total')
    require(all(s['sync_min'] <= s['emits'] <= s['sync_max'] for s in table), 'tick bounds')
    require(all(a['end'] == b['start'] for a, b in zip(table, table[1:])), 'continuity')
require(len(list(compare(rows, rows))) == 20, 'complete nominal windows')
require(len(list(compare(rows, rows[:251]))) == 10, 'partial windows should not be compared')
for mutation, failure in [
    (raw.replace(b'clock-valid=1', b'clock-valid=0', 1), 'clock'),
    (raw.replace(b'native syncs=10000 ', b'native syncs=20000 ', 1), 'sync marker'),
    (raw.replace(b'lookups=1982812 ', b'lookups=1982813 ', 1), 'hit balance'),
    (re.sub(rb'elapsed-ns=\d+', b'elapsed-ns=99999999999999', raw, count=1), 'regression'),
    (re.sub(rb'(?m)^stop=.*$', b'stop=broken', raw), 'stop mismatch'),
    (raw.replace(b'native replay total syncs=1086622803', b'native replay total syncs=1086622804'), 'sync total'),
    (raw[:raw.index(b'native replay total')], 'incomplete run'),
]:
    try:
        parse(mutation)
    except ValueError as exc:
        require(failure in str(exc), failure)
    else:
        raise ValueError(f'negative case accepted: {failure}')
print('G03 checks passed: 1518 samples, 44 verified cuts, 21 bins, 20 closed comparisons, 7 rejected corruptions')
