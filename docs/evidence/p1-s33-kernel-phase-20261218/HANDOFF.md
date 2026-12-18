# S33 quiet kernel phase: bounded comparison

Recorded 2026-12-18 21:37 UTC. Analysis only; physical S33 is still owned by
root. No runner, USB, serial, runtime or guest-source mutation was performed.

## Finding

The unchanged FXSAVE serial tail fits the same finite alternatives pass seen
in S32. Exact original-kernel symbols map the sampled RIPs to the instruction
decoder and static-call fixup. One sample is a decoder prologue; the others
are return epilogues, including the successful prefix-decoder return. These
samples do not identify a spin instruction or halted guest.

At near-equal retired counts, S32 needed 433.932191 seconds for 248,351,665
instructions; current S33 needed 398.45 seconds for 248,358,901. S33 is about
35.48 seconds ahead on this comparison, with a slightly different vendor
initialization path. This is not a controlled whole-boot performance result.

Old S32 ran from 176,245,681 to 248,351,665 retired in 203.536411 seconds,
about 354,266 instructions/second. Its samples moved through apply_retpolines,
apply_returns, instruction field decoders, and then kallsyms expansion by
320,456,378 retired/622.204864 seconds. The S32 serial gap was 13.580295 to
27.931474 guest seconds, ending with Freeing SMP alternatives memory:48K.
Guest time is not host wall time; runtime elapsed counters provide that comparison.

## Evidence identity

analysis.json records the exact resident ELF/map/input hashes, retained S32
log path and archive hash, selected bounded counters and four source-byte
instruction mappings. The ELF hash was recomputed and agrees with its prior
extraction record from the same original fc6f2a37 kernel. The map hash was
recomputed and agrees with the prior original-rootfs/package binding.

The small local byte windows and complete disassembly for those windows remain
at `/workspace/scratch/2c4a84bc3181/s33-kernel-phase-20261218/`.
Only 1,552 source bytes were retrieved for local disassembly; full binaries,
map and full S32 logs remain on their existing VM/laptop storage. Original
ELF bytes can differ from runtime text after kernel alternatives patching;
these are original-source instruction boundaries, not a live memory dump.

## Limits / next step

Sparse samples cannot exclude all future faults, but give no reason to stop
or restart current S33. Its new counters do not show a timing regression.
Old-phase cache hits were low, but aggregate counters cannot distinguish
compulsory misses, collisions or text revalidation. No cache optimization
was attempted. Root requested a separate bounded timer-contract audit next.
