#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Use the synthetic outputs in the private build. Corrupt only in-memory copies."""
from pathlib import Path
import sys
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import report as r


def bad(text, profile, tampered):
    with patch.object(r, 'text', lambda filename: tampered if filename == profile+'-ranges.stderr' else text(filename)):
        try:
            r.report()
        except ValueError:
            return
        raise ValueError('mutation accepted')


def main():
    r.report()
    for profile in r.PROFILES:
        raw = r.text(profile + '-ranges.stderr')
        records = raw.splitlines(keepends=True)
        for i, value in [(0,'bounds 24656 390 389\n'), (1,'fallback 0 0 0\n'),
                         (3,records[4]), (30,''), (-1, 'native replay total syncs=0\n')]:
            copied = records.copy()
            copied[i] = value
            bad(r.text, profile, ''.join(copied))
        for index, value in [(4,'1537'),(5,'4097'),(6,'0'),(7,'0'),(8,'0')]:
            fields = records[3].split()
            fields[index] = value
            bad(r.text, profile, raw.replace(records[3], ' '.join(fields)+'\n', 1))
        for k in ('invalid','saturated'):
            bad(r.text, profile, raw.replace(k+'=0',k+'=1'))
    print('24 in-memory corruptions rejected', file=sys.stderr)


if __name__ == '__main__':
    main()
