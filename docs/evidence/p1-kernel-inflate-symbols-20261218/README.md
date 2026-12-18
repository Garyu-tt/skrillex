# Original-kernel symbol attribution

Read-only inspection of the original stock rootfs found
`/boot/System.map-6.8.0-151-generic`:

- 9,161,619 bytes.
- SHA-256 `7b739b3017a687a719ae89ad5d43974d97e5d99fedaf0ed85015faa66eb54b50`.
- Its MD5 matches the installed `linux-modules-6.8.0-151-generic` metadata.
- The image's `/boot/vmlinuz-6.8.0-151-generic` is byte-identical to the hosted
  run's original input, 15,128,968 bytes, SHA-256
  `fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be`.
  Its MD5 matches the installed `linux-image-6.8.0-151-generic` metadata.

The source rootfs SHA is
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
The image was pinned and read without write access or mounting; its recorded
inode/size/mode/mtime/ctime identity remained unchanged. Full raw image hash
checks are in the preceding static graphics audit. The System.map and kernel
payload copies remain in the owned VM analysis directory
`stock-graphics-audit-01/kernel-symbols-01`; the repository stores the exact
selected symbol rows, lookup receipts and hashes instead of duplicate binaries.

With `nokaslr` and zero load bias, the observed RIPs map as follows:

| RIP | Symbol | Offset |
| --- | --- | --- |
| `ffffffff818ab31c` | `zlib_inflate_table` | `0x34c` |
| `ffffffff818ab34d` | `zlib_inflate_table` | `0x37d` |
| `ffffffff818a8792` | `inflate_fast` | `0x182` |
| `ffffffff818a876f` | `inflate_fast` | `0x15f` |
| `ffffffff818aa546` | `zlib_inflate` | `0x1656` |

These are symbol interval lookups in the matching kernel. They establish that
the sampled PCs are in the inflate implementation; repeated samples alone do
not establish a hang, a call stack or an instruction-count profile.

The first package-metadata lookup used `linux-image`, which records vmlinuz but
not System.map. The resulting analysis assertion was resolved by reading the
correct `linux-modules` metadata. Both raw lookups are retained, and both final
integrity comparisons match. No guest file was modified.

To repeat the address lookup on the saved full map:

```sh
python3 lookup_kernel_symbols.py System.map-6.8.0-151-generic \
  0xffffffff818ab31c 0xffffffff818a8792 0xffffffff818ab34d \
  0xffffffff818a876f 0xffffffff818aa546
```

The helper requires the exact full-file hash. `binding.json`, `receipt.json`
and `matches.json` retain the source identities, data hashes and lookup result.
