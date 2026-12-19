# S34 crypto progress attribution

Root reported S34 at 2026-12-19 00:02:42 UTC: 849,144,809 retired,
105,433 calls, 1576.728076170 elapsed seconds, last serial
`integrity: Machine keyring initialized`. This lane did not observe the live
run. It read only saved laptop artifacts, with no Switch/HTTP or guest action.

| RIP | Exact original-kernel symbol |
| --- | --- |
| `ffffffff817b696f` | `crypto_sha3_final+0xbf` |
| `ffffffff817b6959` | `crypto_sha3_final+0xa9` |
| `ffffffff817b658b` | `keccakf_round+0x18b` |
| `ffffffff817c3bb7` | `jent_memaccess+0xd7` |

The existing full ELF/System.map copies were documented on the VM, which this
assignment excluded. Read-only debugfs instead streamed the same System.map
from the preserved laptop original root image. Its exact 9,161,619-byte size and
SHA256 `7b739b3017a687a719ae89ad5d43974d97e5d99fedaf0ed85015faa66eb54b50`
match the prior original-kernel binding; the image stat identity was unchanged.
No ELF or whole filesystem image was transferred or modified.

The already-verified S33 final backup contains 42 runtime samples in these
crypto function ranges. The first retained match is 745,017,356 retired at
1291.141238361 seconds; the last is 921,276,428 at 1773.407699584 seconds.
After S33's `Machine keyring initialized` at guest74.626643, serial advances
to `Freeing initrd memory` at108.643968, then to virtio-blk/vda and eventually
`Run /init`. This is a previously completed SHA-3/Keccak/jitter-entropy phase.
The current S34 sample falls inside its earlier observed instruction/time
range. This is evidence against a new unexplained stall, not a precise
performance comparison or a proof of the current phase's eventual completion.

`evidence.json` keeps exact source paths, hashes and only bounded selected
records. The full 2,391,071-byte runner and 25,726-byte serial remain on the
laptop; the map was streamed and only four symbol matches returned. No checkwx
experiment, compilation, guest launch or restart was performed.
