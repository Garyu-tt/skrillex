# Profile 16 with 1024 MiB: current contract rejects it

Assessment on source `37c66b9c6fd4dbb337d325592789675758e9b64f`, tree
`e39c1599cfdcc39d8d88baa26dfc7a2dbc14d30e`. No runtime source was changed.

## Reproduced result

The existing ABI2 encoder returns `SKR_LINUX_DIRECT16_CAPACITY` for two
512 MiB descriptors. The output mailbox remains byte-for-byte unchanged.
The otherwise identical three-descriptor input succeeds with 1536 MiB.
The exact probe, compiler argv, source hashes and output are retained in
[receipt.json](evidence/p1-profile16-1024-assessment-20261218/receipt.json).

```text
banks=2 ram_mib=1024 encode=capacity mailbox_unchanged=1
banks=3 ram_mib=1536 encode=ok mailbox_unchanged=0
ABI=2 max_descriptors=16 installer_floor_mib=1536
```

This is an explicit software policy in the current shared profile contract.
It does not establish a general Linux or x86 architectural minimum of 1536 MiB.

## Gates that apply

`SKR_LINUX_DIRECT16_INSTALLER_BYTES` in
`include/skrillex/linux_direct16.h` is `0x60000000`. Both
`source/linux_direct16_abi.c::validate_contract` and
`source/linux_direct16_layout.c::validate_layout_contract` reject a lower
sum of descriptor sizes. Accepting a descriptor count does not bypass this
capacity check: the ABI allows up to 16 descriptors, while the hosted adapter
has allocation slots for six 512 MiB banks.

The hosted CLI and `replay_profile16_prepare` independently admit only
1536 and 3072 MiB. Adding 1024 to these two checks alone would therefore
still fail before a valid mailbox or guest layout can be constructed.
The source's existing installer-capable and 3 GiB report flags continue to
refer to their established capacity thresholds.

The ordinary hosted runner already accepts 1024 MiB with a contiguous map.
Removing `--profile16` also changes the initial page tables/E820 and
`replay_system.c` configuration: it disables `canonical_pair` and selects
the ordinary device-clock mode. It is not a qualified substitute for the
accepted profile16 Linux continuation.

## Follow-up decision

The requested small CLI/layout extension is blocked by the shared contract.
Any lower-memory profile needs an explicit policy design and corresponding
ABI/encode/decode/report/layout/boot-parameter/MMIO qualification. The
1536/3072 contracts and the frozen native addon remain available for rollback.
A separate host memory/storage budget must still show that the chosen guest
RAM and resident disk/cache allocation fit; accepting a smaller guest layout
alone cannot establish that budget or a KDE boot.
