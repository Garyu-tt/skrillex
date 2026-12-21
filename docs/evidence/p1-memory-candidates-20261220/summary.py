# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate a cumulative memory-candidates v1 and fixed-cache v2 projection.

Inputs are numeric fields from two matched pairs. No file or device I/O.
Pass left=None only for a complete interval starting at the run's origin.
"""
FIELDS = 'paged_full paged_full_bytes eligible_full earlier_way staged shorter_bytes ad_restores extra_probe_bytes'.split()
BASE = ['hit_full', 'fetch_ad_commits']
COORD = ['final', 'retired', 'calls']


def need(condition):
    if not condition:
        raise ValueError('inconsistent memory candidate sample')


def validate(d):
    need(all(type(v) is int and 0 <= v < 2**64 for v in d.values()))
    need(d['ad_restores'] <= d['staged'] <= d['eligible_full']-d['earlier_way'])
    need(d['ad_restores'] <= d['fetch_ad_commits'])
    need(d['eligible_full'] <= d['paged_full'] <= d['hit_full'])
    need(d['paged_full'] <= d['paged_full_bytes'] <= 960*d['paged_full'])
    need(16*d['ad_restores'] <= d['extra_probe_bytes'] <= 960*d['ad_restores'])
    need(d['shorter_bytes'] <= 944*(d['staged']-d['ad_restores']))
    need(d['shorter_bytes']+d['extra_probe_bytes']+16*(d['eligible_full']-d['ad_restores'])
         <= d['paged_full_bytes'])


def project(pair):
    fixed, memory = pair
    for sample, version in ((fixed,2), (memory,1)):
        need(sample['version'] == version and sample['overflow'] == 0)
        need(sample['final'] in (0,1))
        need(all(type(sample[k]) is int and 0 <= sample[k] < 2**64
                 for k in COORD + ['version','overflow']))
    need(all(fixed[k] == memory[k] for k in COORD))
    need(set(memory) == set(COORD + FIELDS + ['version','overflow']))
    d = {**{k: fixed[k] for k in BASE}, **{k: memory[k] for k in FIELDS}}
    validate(d)
    return d


def interval(right, left=None):
    """Each pair is (fixed_v2_dict, memory_v1_dict) from the same run."""
    d = project(right)
    if left is not None:
        p = project(left)
        need(not left[0]['final'] and all(left[0][k] < right[0][k] for k in ('retired','calls')))
        d = {k: v-p[k] for k,v in d.items()}
        validate(d)
    full, paged, eligible = d['hit_full'], d['paged_full'], d['eligible_full']
    return dict(**d, eligible_of_full=eligible/full if full else None,
                eligible_of_paged_full=eligible/paged if paged else None,
                not_staged=eligible-d['earlier_way']-d['staged'],
                modeled_copy_bytes_avoided=d['shorter_bytes']-d['extra_probe_bytes'])
