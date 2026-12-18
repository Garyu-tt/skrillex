# Stock Ubuntu with a connected software scanout: recorded F3 stop

Status of this packet: **FINISHED, NOT ACCEPTED**. The full guest started on
2026-12-18 at 14:17:41 UTC (16:17:41 Europe/Kiev) and stopped naturally at
14:57:12 UTC (16:57:12 Europe/Kiev), after 2,370.946 seconds. The original
initial snapshot and `runner-prefix.log` are retained; complete `runner.log`,
`serial.log`, `result.json` and receiver events now record the final outcome.

## Actual result

The runner returned exit code 3 with:

```text
stop=unsupported guest instruction rip=000076d1dcaf0053 retired=1876976031 opcode=f3 memory=00007ffdf0ee16c8 port=0021 calls=231053
```

One software scanout was connected. The guest submitted zero GPU commands,
fences and frames; no KDE or graphical-target marker was observed. The final
serial line is `Freeing initrd memory: 19200K` at guest time 193.378930. The
disk received 12,288 read bytes, zero writes and zero guest flushes. Both the
original image and the mutable copy finish with the original SHA256
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
The original file identity and digest are unchanged. No supervisor bound or
manual signal stopped this run.

| Final artifact | SHA256 |
| --- | --- |
| Result JSON | `b2745cee234132c242b1ad406815ed3c54fa7cf3e373013fc9c425a635631688` |
| Runner log | `ac4ce5fe98418a55daa4977c400dcda609f599802cd2e265c71f93cbac974dc2` |
| Serial log | `4bca07cce2f888ebd0674b7b9d725473a93b0b2364ea185ae12bf9251a4ab0c0` |
| Receiver events | `2ecd24385e1aa80e2557143e06b91266e0727d43915e4d55c24b4836effdd3df` |

This changes the observed unsupported opcode from the preceding hosted run's
`66` to `f3`. It does not by itself prove the previous SHUFPD attribution:
fresh host entropy and ASLR can choose a different execution path. The retired
count is slightly lower than the preceding run. This frozen runner predates
the opt-in code fingerprint, so the exact stopped ELF instruction remains
unattributed.

`f3-static-candidates.json` records a bounded static search of the original
initrd's ld.so, libc and busybox executable segments. Among those three files,
only ld.so at virtual/file offset `0x26053` starts with F3 at page offset
`0x053`; its first 15 bytes hash to
`6b142b614537986bd4f20fe9315d35d817164d36a554d806c9cfb9cd31d4b358`.
This is a candidate for the next fingerprint comparison, not live attribution
or an exhaustive search of all possible executable mappings.

## Frozen execution identity

| Item | Value |
| --- | --- |
| Source commit | `5f00a9f37cb681d0f84579ee10dc63b781b581ca` |
| Source tree | `55071e66b19cc20862d7679a598f5ea9e33395b0` |
| Runner | `ld16-reference-software-capture`, 374,736 bytes |
| Runner SHA256 | `5a79402dfea08ba561b81f4fd14e3d40cf22b478ad8a9cc970bfd7a26ba00da3` |
| Source archive SHA256 | `95ab184b9fb5293306a49df6b8608acbb4d3048a56588148c364b726ee0f3f83` |
| Runtime package SHA256 | `266e4129877e05f94cb89a2afd757c35f870c53ab0f4de4b109c9d3642345722` |
| Plan SHA256 | `ebbe794042dc82b32c1eb57af2fce0be69cbdfb85a2b66cf9e2f090adc859f44` |
| Supervisor PID / starttime | `1226777` / `179729015` |
| Runner PID / starttime | `1227036` / `179732240` |

The PID/starttime pairs are identities, not permanent PID reservations. Verify
`/proc/PID/stat` starttime and executable before any later process operation.
The supervisor targets only its owned timeout process group and never stops
other runs. No Switch or COM operation was performed.

VM directory:
`/srv/mirbi/memory/projects/p1-proshka-20261218/stock-desktop-capture-01/`.
Its `run-01/` contains the completed `serial.log`, `runner.log`, `progress.json`,
`started.json`, process identity and `result.json`. The repository keeps the
initial progress sample and stores the last sample as `final-progress.json`.
Its `capture/` contains receiver events and actual scanout/cursor captures when
the guest submits them. No synthetic image is substituted for guest output.

## Inputs and bounds

The original stock files remain under
`/srv/mirbi/memory/projects/p1-a6a743/stock-desktop-hosted-01/inputs/`.
The original `run-01` directory was not changed. The new writable disk has a
different inode and starts with the same SHA256 as the original:
`32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`.
It was created with `cp --reflink=auto --sparse=always --no-clobber`; both 3 GiB
files were hashed and checked before launch. The original source disk is held
read-only under a shared lock, and the supervisor verifies it again at exit.

The command selects reference execution, 1,536 MiB guest RAM, host-seeded RNG,
host RTC, stock kernel Zstd loading, libslirp, original root UUID and
`systemd.unit=graphical.target`. Output is explicitly
`software-rgba:1280x720:120`, with the existing llvmpipe renderer and one complete
host presenter. The separate runtime preserves pinned copies of libvirglrenderer,
libslirp and libzstd, and the complete library/input pin list is in the plan.

Bounds are 8,000,000,000 retired guest instructions, 1,100,000 calls, 7,200 seconds
plus five seconds TERM/KILL grace, 6 GiB host virtual address limit, zero core
dump size, nice increment 10 and 256 MiB per log. The receiver has its existing
bounded archive/event behavior and continues updating latest output after the
first 120 archived frames. **There is no shell-plus-30-second stop**: systemd,
shell and first-frame observations are markers only. Guest input is a new FIFO;
no commands were injected.

## Build and preparation evidence

`source-manifest.json` pins all 336 exported source/header/tool/test files.
They were extracted from the exact commit, compiled locally with preserved
private dependencies, verified unchanged, transferred and verified again on the
VM. `build.py`, the complete compiler arguments, output hashes and logs are
preserved. The active root worktree was not edited to produce this runner.

The one-instruction preflight uses the original kernel and initrd. Its expected
exit code is 3 with `stop=guest instruction budget exhausted`, retired=1. It
confirms `connected-scanouts=1`, llvmpipe, Zstd and owned output cleanup before the
full run, and records zero frames as expected for this tiny control. It does not
test Ubuntu userspace. `preparation-notes.json` corrects an environment field in
that control's receipt and distinguishes the first tool error from an inferred
timeout cause. The original receipts are retained.

`make_run_plan.py`, `run_stock_capture.py` and `prepare_and_launch.py` preserve
the exact bounded launch procedure. To repeat, use a fresh directory, a fresh
disk copy and new output/FIFO paths, rebuild and pin the corresponding plan,
then execute the supervisor with that plan's SHA256. These scripts intentionally
refuse to overwrite the existing run or accept a changed plan/input/binary.

## Next acceptance checks

1. Launch the next original-image run from frozen `669e879` with
   `--code-fingerprint`, a new mutable disk and new logs. Match the actual
   stopped executable code-window digest against the original ELF before
   assigning this F3 stop to a particular instruction. No entropy seed was
   retained for reuse; the next run uses fresh host entropy and existing
   diagnostic redaction.
2. Record original userspace/systemd, VirtIO GPU initialization and graphical
   target milestones. Continue through shell; inspect actual captured frames.
3. Validate frame sizes and SHA256 against their metadata, and re-read metadata
   when using the individually atomic latest-file pair. Interpret the recorded
   orientation and consult events for disable/reset state.
4. Require a reproducible visible KDE session before claiming desktop success.
   This software host control cannot establish Tegra acceleration or physical
   Switch panel output.
