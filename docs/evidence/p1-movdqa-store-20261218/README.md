# Legacy MOVDQA memory-store qualification

The decoder change is commit `f622be1e1c89537b8a08f1fcc94c8267614a3a28`, tree
`a9e34ad3a587793ce4225610f36fb2ee45f51f6b`, on exact predecessor
`76261bf5fa9e77d06c2331fbcda164aa18af7ae2`. This packet records independent
source/state review, the original host regression controls and a new exact-source
AArch64 qualification. No guest binary, kernel, CPUID policy or runtime memory
helper was changed.

## Actual cause and supported subset

An unchanged Alpine 3.25.1 network fixture on the hosted reference engine stopped
at `66 0f 7f 04 04`, `MOVDQA [rsp+rax],xmm0`, RIP `0x7fb4ded5fb28`.
The original libcrypto.so.3 is 4,997,904 bytes, SHA-256
`562391bace1db9f892b4c99fbba2d682b0035eb0374fe7e90e073c7189297c19`.
The captured instruction/context uniquely matches ELF virtual/file offset
`0xafb28`; the load base is inferred, not independently captured from guest maps.

The instruction's effective address is **`0x7ffea25a6400`**, computed from the
captured RSP plus RAX. The runner's separate `memory=...6410` diagnostic field
describes an earlier operation and is not this instruction's address. All 16
GPRs, all 16 XMM registers, flags/MXCSR and the 64 captured destination bytes were
compared directly with the new regression. Uncaptured page tables, descriptors
and control metadata remain explicit test scaffolding.

The eight-line production diff routes mandatory-66 memory opcode `0f 7f` through
the existing aligned 16-byte MOVAPS store transaction and ignores REX.W for this
form. Register `7f`, NP/MMX and F2/F3 forms remain unsupported. Adjacent F3 MOVDQU
stores in the original library are pinned source context, not a completed guest
test. Existing control checks, alignment faults, precise staged RAM writes and
default-profile exclusion remain in force. Existing noncanonical-address
fail-closed behavior is unchanged; complete new #SS/#GP delivery is not claimed.

## Results

| Check | Result | Evidence |
| --- | --- | --- |
| Same final test with exact old decoder | Fails at the full actual instruction, zero instructions retired | `host-controls/predecessor-final.stderr` |
| Candidate host USIR and default profile | PASS | `host-controls/final.json` |
| Fresh VM build of exact clean f622 | PASS; host SIMD binaries reproduce the original candidate hashes | `hosted-build/build.json` |
| AArch64 full SIMD regression, Cortex-A57 | PASS in both USIR and native AArch64 execution modes | `native/x64-system-sse-move.stdout` |
| AArch64 default-profile exclusion | PASS | `native/x64-system-sse-move-default.stdout` |
| Independent decoder/state review | PASS within the qualified subset | `independent-review.json` |

The success matrix covers 384 combinations of source XMM, CPL, address form,
end-of-page placement and REX.W. The same suite exercises page permissions,
missing RAM/MMIO refusal, all 15 unaligned offsets, control-fault precedence and
truncated fetch. Native tests used GCC 15.2 and qemu-aarch64 Cortex-A57; both test
stderr files are empty. The source donor d664 was checked unchanged before and
after cloning/building. This is an exact clean f622 checkout, not a patched donor
whose HEAD labels a different source tree.

Native full-suite binary: 985,432 bytes, SHA-256
`b6660310f51acb3a33ac1e796228ea36309deb5be28be5a44302673847c17f8b`.
Default-profile binary: 849,696 bytes, SHA-256
`cae196329df7730dc696c69276ea3d68417854739d7929327ebe43d07603ba1e`.

## Reproduction and evidence limits

`native/build-native.py` preserves exact source/bundle/toolchain checks, commands,
stdout/stderr hashes, binary hashes and donor-state assertions. On the pinned
toolchain the test commands are:

```sh
make -j2 CROSS_CC=/usr/bin/aarch64-linux-gnu-gcc \
  build/aarch64/x64-system-sse-move \
  build/aarch64/x64-system-sse-move-default
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-sse-move
qemu-aarch64 -cpu cortex-a57 build/aarch64/x64-system-sse-move-default
```

`native-evidence.tgz` preserves all 23 raw qualification files plus their export
manifest; SHA-256 `11ea8096a20ad8b81d9026b6f4ecc7c968cfd2232abe1a431701479ff460d31a`.
`hosted-build-evidence.tgz` preserves the new hosted build recipe, exact source
bundle, raw command output and manifest; SHA-256
`9daf3322a7d9516295aa3f32557c0399592488d83fc6ce728033d74a17f9f2b6`.

The original network witness used the diagnostic kernel. It established DHCP
and DNS, not completed HTTPS/package installation. A new whole-guest network08
continuation was running when this qualification packet was sealed; its result
must be reported separately. None of this packet claims physical Switch
execution, a stock-kernel acceptance, graphical presentation or P1 completion.
