# Original Ubuntu xmessage reaches the G09 IMUL loop

On an isolated display the unmodified Ubuntu xmessage client mapped a 520×140
window at (40, 40) with depth 24 on both native AMD64 and QEMU user mode.
Both clients closed with exit code zero and empty stdout and stderr. The
QEMU trace included **32 entries into blocks containing the exact word
multiply** from the [physical G09 stop](https://github.com/Garyu-tt/exoboot/commit/a4c2e51f682ecdc8d16af7244ba98eef1bedcd5d).

The earlier system decoder stopped at the same libXaw7 offset in both blocks.
The updated decoder consumed both completely and accepted every recorded
translation block on the measured path. This tests instruction coverage.
The [48-byte stateful test](../p1-native18-xaw-20261221/sequence/)
separately checks arithmetic and machine state. [The physical G10 launch](https://github.com/Garyu-tt/exoboot/commit/7e5798a4456cd5c819503d9b520a98771784cb3b)
includes the real Switch IMUL test. A displayed guest window on the console
still needs its own observation.

## Measurements

| Measurement | First accepted trace | Independent build and run |
| --- | ---: | ---: |
| Translation blocks | 14,636 | 14,644 |
| Dynamic block entries | 2,647,426 | 2,647,806 |
| Instruction positions counted separately in each TB | 70,854 | 70,852 |
| Verified libXaw7 blocks | 1,199 | 1,199 |
| Native17 unsupported blocks | 2 | 2 |
| Native18 unsupported blocks | 0 | 0 |
| First, loop back and following block entries | 1, 31, 1 | 1, 31, 1 |

The first 48-byte block starts at 0x24c38. The return edge enters at
0x24c40, eight bytes later. The straight-line bodies contain 13 and 10
instructions, respectively, including the multiply at 0x24c44. The final
conditional branch falls through to 0x24c68. The bytes match the existing
48-byte fixture and the 15-byte fingerprint at the fault. The entry
counts describe this local client only. QEMU block entry logging cannot
establish an instruction retirement count on Switch.

## Method and controls

The run uses a temporary Xvfb display inside a fresh bubblewrap namespace
with no host display socket, no host network and no inherited environment.
The server can warn that the private socket directory belongs to a non-root
user. The test checks an initially empty display, the mapped top-level
geometry via XGetWindowAttributes and an empty display after each client.
The client loads the 16 original files listed in [client.sha256](client.sha256).
Only the client, the original loader and the named libraries come from the
guest. The server, XKB data and QEMU are local test tools.

The geometry and colors follow G02. The test uses a synthetic 32-digit
label, a two-second timeout and Xvfb built-in fonts. It does not collect
pixels, reproduce the physical renderer, inspect another display, start
a guest operating system or run a guest login session. Font availability,
CPU feature selection, timing and system activity can produce other paths.

QEMU logs AMD64 translation bytes and entry PCs in the same execution with
chaining disabled. The trace lives on a private tmpfs until the namespace
exits. The test verifies equality of translated and entered PC sets, checks
every block attributed to libXaw against its ELF bytes, and feeds the same
blocks to both compiled probes. It uses the system dispatcher followed by
the one-instruction system lifter on an ordinary instruction. Each successful
step must consume 1–15 bytes and stay inside the block. The experiment
does not emulate kernel dispatch, execute generated ARM code or measure
timing. Using a standalone user-mode lifter would miss system instructions
and produce spurious failures.

Earlier exploratory runs with a 64 MiB trace cap, an overly short window
poll and a filter based on a different execution were discarded. A single
run now supplies both addresses and bytes. The trace parser checks labeled
vDSO entries as well. The comparison allows aggregate startup counts to
vary and requires the same stable loop measurements.

## Reproduce

Use a Linux AMD64 host with bash, GCC, Git, Python, dpkg-deb, bubblewrap,
qemu-x86_64, xkeyboard-config-2, libX11 and the dependencies of Xvfb.
The binary and package hashes are pinned. The six Ubuntu .deb files in
[packages.sha256](packages.sha256) are extracted locally without system
installation. Supply the original files from the verified Ubuntu image
and a checkout with both exact source commits. The last directory must
be unused. TEST_CORE selects an available CPU, default 2.

~~~sh
sha256sum --quiet -c SHA256SUMS
python3 -B -m unittest -q test_report
bash run.sh "$SKRILLEX" "$DEBS" "$LIBS" "$XMESSAGE" "$NEW_DIRECTORY"
~~~

The two source commits are `c84b347c01184a3dbbba8d80ca5927938fd53df8` and
`8725ef5df3d32e8d699586880e7f425cba21dd72`. The [report](result.json)
contains no raw trace, guest code, console log or screenshot.
