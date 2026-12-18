# Network CPU follow-up: XORPS passed, actual MOVAPS register stop preserved

The unchanged Alpine network fixture on integrated source `0dbfcf2f` passes DHCP and real DNS. After CPU XORPS fix `8fb6a413`, it advances to OpenSSL `MOVAPS xmm3,xmm0` at RIP `0x7f572d105eee` (414,068,191 retired instructions). The original ELF matches uniquely at file/virtual offset `0x9ceee`; full registers, bytes, original disassembly, source/build hashes, serial and stop logs are preserved. HTTPS/package download is not complete. These runs use the P1 diagnostic kernel, not an accepted stock distribution kernel.

`reference-0dbfcf2-network-03` was rejected at source-tree preflight before guest execution. The corrected, strictly checked `network-04` is the actual run; both records remain present.

## Qualified XORPS fix

`xorps-host` preserves the hosted SIMD/default passes and the same-witness negative control using the old CLC decoder. `xorps-arm64` contains the separate agent's complete native compile commands, compiler identity and raw qemu-aarch64 cortex-a57 runs. Both the reference and native AArch64 modes pass. Every actual project compilation unit and transitive project header was independently compared between CPU source `8fb6a413` and integrated GPU source `790ff493`: bytes are identical. These are native-code regression results, not physical boot evidence.

## New bounded OpenSSL loop correction

Source `fe7b17784ab7b5a730230a6062f3c696c8a9fd31` implements both legacy MOVAPS register directions and ignored REX.W for the already supported memory forms. Register moves reuse the existing staged 128-bit move. It also handles the exact nearby original instructions PSRLQ/PSLLQ immediate and ORPS. Those adjacent instructions are statically attributed continuation bytes; they are not reported as prior actual guest stops.

The hosted suite covers every MOVAPS register pair in both encodings, self-copy, REX extensions and CPL0/CPL3; all 256 qword shift counts with an independent per-bit oracle; register/memory ORPS; the exact nine-instruction original ELF sequence through its first store with synthetic stack contents explicitly identified; memory protection, full-width reads, PTE side effects, precise faults, control-fault priority, alignment, fetch truncation and the default profile boundary. The old 8fb decoder fails on the actual MOVAPS witness with zero retirement; the new decoder passes. The packed shifts zero each lane at counts >=64 and never shift a C integer by 64 or more. No added SIMD instruction mutates flags or MXCSR.

The new source's actual Alpine continuation and AArch64 gate were still pending when this evidence commit was sealed. Subsequent receipts must record their own exact source and outcome. No guest library, application, kernel, CPUID capability advertisement, physical driver or accepted checkpoint was changed by these fixes.

## References

- Intel SDM instruction semantics: https://intel.github.io/SDM/instruction/MOVAPS.html
- Intel SDM logical OR: https://intel.github.io/SDM/instruction/ORPS.html
- Intel SDM packed shifts: https://intel.github.io/SDM/instruction/PSRLW-PSRLD-PSRLQ.html and https://intel.github.io/SDM/instruction/PSLLW-PSLLD-PSLLQ.html
- Intel SDM Volume2: https://cdrdv2-public.intel.com/774492/325383-sdm-vol-2abcd.pdf

All archived bytes in this evidence directory are covered by `SHA256SUMS`; hashes describe the artifacts, while test scope and limitations are stated above and in `followup-validation.json`.
