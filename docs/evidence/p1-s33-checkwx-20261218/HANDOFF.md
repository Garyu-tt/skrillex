# S33: finite ESPFIX checkwx scan completed

## Observed result

The original Ubuntu 6.8.0-151 kernel printed `x86/mm: Checked W+X mappings: passed, no W+X pages found.` at guest 194.317269 s. The saved physical observation is 2026-12-18 22:31:58.531916 UTC; its last runner sample was 1,886,520,542 retired instructions, 237,382 calls, and 3819.446327501 wall seconds. This closes the suspected checkwx stall. It does not claim a terminal run result, root mount, or graphical frame.

The earlier saved observation at 22:27:02.996664 UTC contained the 26-second soft-lockup report at `effective_prot+0x79`, reached from `mark_rodata_ro -> ptdump_walk_pgd_level_checkwx`. The runner was still advancing. Only the requested last 90 saved serial lines and the later last 6 lines were read; both are included here.

## Causal evidence

The captured address `ffffff2059067000` lies in the standard ESPFIX region `ffffff0000000000..ffffff7fffffffff`. For this stack page, the original kernel creates 4 PUD clones × 512 PMD clones × 32 PTE aliases: 65,536 mappings of one stack page. The checkwx walker visits all 4 × 512 × 512 = 1,048,576 leaf slots across the associated 4 GiB virtual stripe, including absent leaves. This is virtual aliasing, not 4 GiB of physical stack memory.

The address selects PUD129, PMD200, PTE103 in a stripe starting `ffffff2000000000`. PTE103 has byte offset `0x338`, exactly matching saved R15 `ffff888004871338`. The saved leaf `8000000004872121` refers to stack page `0x4872000`, with the original ESPFIX NX/read-only/global/accessed/present template `8000000000000121`. CR3 `0x363c000` also matches original `init_top_pgt`.

Selected original ELF bytes independently confirm the 4/512/32 clone loops, finite address/pointer increments in the correct `walk_pte_range` at `ffffffff8144b790`, and the callback/register relationship. There is another same-named function at `ffffffff813ec860`; it was not used for this diagnosis. The original return-thunk jump at `effective_prot+0x79` is replaced by RET in the saved runtime code, consistent with boot alternatives; the ELF is not presented as a live RAM dump.

The upstream v6.8 walker contains no `cond_resched` in these inner loops. A finite large scan under slow translation can therefore produce a watchdog warning. No anomalous physical mapping, nonterminating cursor, or timer/accounting fault was established. Actual completion is stronger evidence than a remaining-work estimate.

## Measured interval and limits

The two saved observation timestamps are 295.535252 wall seconds apart; their reported retired samples differ by 160,235,520. Serial guest time advances 21.804020 seconds from watchdog to pass, or 46.891901 seconds from the prior rodata-gap message to pass. These are saved-sample intervals, not exact entry/exit timing of checkwx.

No guest setting was disabled. No current S33 process, hardware, live memory, runtime, or input was modified. The optional future host-monotonic mode was not active and has no demonstrated speed claim here.

## Reproducibility

- `diagnosis.json`: exact source paths and SHA256 seals, config, register arithmetic, runtime identity, observations, upstream explanatory source URLs/hashes.
- `kernel-windows.json`: seven bounded original ELF ranges (3,216 raw bytes), VAs, hashes, and base64.
- `first-watchdog-tail.log` and `completion-tail.log`: normalized bounded saved serial excerpts.
- Existing `../p1-kernel-inflate-symbols-20261218/binding.json` ties this kernel to the preserved stock image and runner input.
- Full original ELF/System.map remain on the VM; full observations remain on the laptop. No large image or full journal is duplicated in Git.

## Later bounded root observation

Root's subsequent read of S33 serial confirms the built-in virtio block driver bound vda at guest 111.664758 s and reported 6,291,456 blocks of 512 bytes (3 GiB). Root also observed `Checking user space page tables` at guest 194.824138 s; the 22:34:38 UTC runner sample had advanced to 1,974,650,078 retired instructions. These observations were reported by root from its bounded read (`s33_virtio_serial_read`), not reread in this lane. Disk discovery/capacity is demonstrated; a root mount and DRM frame are still unconfirmed.

The broader task, including the later user-page-table check, continues. Do not rerun the completed kernel-check diagnostic or disable guest checks merely because the warning occurred.
