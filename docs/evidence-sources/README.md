# Historical SoftFloat source snapshots

These are new archival containers for **original source bytes**, recovered
from existing Git objects. They do not contain new test results and do not
qualify today's extended implementation. No file in either original evidence
directory was modified or resealed.

| Archive | Recovery commit | Original records | Files | Compressed bytes |
| --- | --- | --- | ---: | ---: |
| `p1-softfloat-foundation-20261218.tar.gz` | `5f47fb4d8b59723f1b36073ccbd12634211c0590` | Non-evidence entries in `docs/evidence/p1-softfloat-foundation-20261218/evidence-manifest.json` | 55 | 41,968 |
| `p1-x87-softfloat-20261218.tar.gz` | `05d1562cb052a3b69899bf9264a35e9957112251` | `docs/evidence/p1-x87-softfloat-20261218/source-freeze.json` | 90 | 72,656 |

Every recovered file was selected by matching its already recorded SHA256.
The foundation archive contains 283,865 source bytes; the ext80 archive
contains 544,874. Recovery from the first commit above does not change the
foundation packet's recorded qualification base or source identities.

Container SHA256 values:

```text
a0d903f1f4038bb8f0368b92cac87d22bb9091af0d2a4bd9b7c1aa9353bf6bdd  p1-softfloat-foundation-20261218.tar.gz
9fd6e5746093e814dc456a95fa2f5f2764ff4d5567da90f94252e7028483b686  p1-x87-softfloat-20261218.tar.gz
```

The evidence verifiers use the original per-file seals as the authority.
They read these archives without extracting or executing their contents,
require exact inventories, and reject links, unsafe names, duplicate files,
missing or extra files, and hash/size mismatches. The archive helper imposes
size bounds and uses explicit checks that remain active under Python `-O`.
Source snapshots are outside the original evidence directories so their
sealed artifact inventories remain unchanged. No Git history or network is
needed to verify a shallow CI checkout.

The ext80 archive retains the original Makefile. The existing separately
sealed `integration/original-Makefile.txt` and `qualified-Makefile.txt` still
establish the recorded integration change; strict mode compares current
source to that integrated freeze.

## Historical checks and current execution

Both evidence validators now label their result as historical. They also
run the current vendor-integrity verifier as a separate check. Each CI job
continues to build and execute its current numerical corpus with UBSan;
historical results are not used in place of that execution.

```sh
python3 -B tools/verify_softfloat_evidence.py
python3 -O -B tools/verify_x87_softfloat_evidence.py
python3 -O -B tests/historical_source_regression.py
```

`verify_softfloat_evidence.py --strict-source` additionally requires the seven
original qualified input hashes in today's checkout. The ext80 verifier's
existing `--strict-source` still requires all 90 integrated source hashes.
Both modes correctly reject the current extended tree; historical bytes are
never substituted for current files in these strict checks.

To reproduce either container, use `git show RECOVERY_COMMIT:PATH` for each
path in its original records and first verify every recorded SHA256. Write
members sorted by path as USTAR regular files, mode `0644`, UID/GID and mtime
zero, empty user/group names, then gzip at level 9 with mtime zero. The
archival Python source helper is deliberately separate from this recovery
process; CI cannot silently regenerate snapshots from current files.
