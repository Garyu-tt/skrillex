# ARM64 qualification of the frozen integrated runtime

The integration in [draft #1696](https://github.com/Garyu-tt/skrillex/pull/1696)
has an exact ARM64 build and completed software controls. This record adds no
production changes. It does not claim physical execution, a completed stock
guest boot, guest GPU acceleration, or optical presentation.

| Input | Identity |
| --- | --- |
| Local integrated source | `d664a40d456fafca979ea6f6ea6b8cac2b570455` |
| Published equivalent source | `fa09be30ef5511def3e4e8a16915bffcd454a040` |
| Identical Git tree | `bd9747e03e92d9575ef713c29204a0d85b8939ad` |
| Exoboot native owner/presenter/factory | local `9d8d0e68abaf08244226405255348e5a50bc61e0` |
| Compiler | ARM64 GCC 15.2.0; SHA256 `50d0961827e521a7c06d7794d4b15282559a117d365a149aaca5726917ab1603` |
| Addon | 1,371,264 bytes; SHA256 `e3c75100fa16565a70d678c7ce549079e7f11719939f09d27015941861d50e00` |
| Runtime binary | 521,496 bytes; SHA256 `73cde071b1df44047c75026a5f0f21c2a214a6b7aca2f181cb653e6886845df8` |
| Runtime manifest | SHA256 `df7530d52f1114a7c1c45618f30082bf29db49df85ec342f981de00688fa99df` |

The full package lives in the Exoboot evidence path
`docs/evidence/p1-integrated-native-runtime-20261218/`, prepared in local commit
`1713754526e37f7e24e5760652baf8d8daa7c023` for
[Exoboot draft #287](https://github.com/Garyu-tt/exoboot/pull/287). This local
commit identifier is provenance, not a claim that GitHub retains the same
commit object after publication. That packet includes the addon, manifest,
complete source/build recipes, dependency/copyright receipts, raw outputs and
all previous build failures. Its `build-history.tar.gz` is 58,572 bytes with
SHA256 `139ad02858cdb78880ab2380be367e56c40935b9147d68eb8e8394a811a94f91`.

## Actual ARM64 software results

These commands ran under `qemu-aarch64 -cpu cortex-a57`; no physical device was
opened by the build lane.

| Control | Result |
| --- | --- |
| Both complete SIMD move targets | PASS, including fe7 MOVAPS/PSRLQ/PSLLQ/ORPS cases. |
| `replay-input` with private libevdev | PASS. |
| ELF loader unit | PASS. |
| Actual libslirp ARP/DHCP | PASS. |
| Actual closed-socket SIGPIPE protection | PASS. |
| Private loader dependency closure | PASS; libslirp/GLib/PCRE2/libatomic resolved together with the qualified EGL/VirGL/libc directories. |
| Ordinary native serial fixture | Exact `cI`, expected halt status 3. |
| Explicit extended budget and refusal controls | PASS. |
| Production factory invalid-output cleanup | Rejected with status 2 before opening graphics. |
| Native Zstd/ELF synthetic image | Exact `EZIBCD\0`, four load segments and matching hashes, both ordinary and profile16 layouts. |
| Explicit missing `nokaslr` and truncated Zstd | Both rejected with status 2. |
| Original Ubuntu kernel entry | Exactly 1,000 retired instructions and one call, budget stop at RIP `0x100084f`, profile16/1,536 MiB. |

The last control uses the unchanged original kernel SHA256
`fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be`
and extracted ELF SHA256
`f883f62f6ac4bc06f4e295f74f16fccf10eece84c249aee772b4297a70ddf390`.
It is a bounded loader/entry check, not another cold Linux boot. Its raw stderr
is copied here to make that limit directly reviewable.

The exact source freeze does not contain the later MOVDQA store fix. That fix
has its own source and qualification lane; it must not be silently substituted
for this package in a physical result.

## Preserved preparation boundaries

The initial dependency check failed on missing `libatomic.so.1`; the exact
original ARM64 package was added privately, then the real network controls
passed. The first combined compilation also exposed the unconditional POSIX
macro in `replay_net.c` after a CPU forced include had already loaded glibc
feature definitions. The build compiles that unchanged host adapter as a
separate object with its ordinary POSIX scope. No warning was disabled, and no
source, guest kernel, guest module or guest package was patched.

A negative fixture originally omitted `--cmdline`, which selects the existing
default command line containing `nokaslr`. The actual status 3 was therefore
correct. The test was corrected to pass an explicit command line without that
token; it then rejected the input before guest execution. The already compiled
binary and all prior successful controls were retained unchanged.

Physical execution and stock guest VirtIO-gpu attachment are recorded by the
physical operator in the separate S30 packet. Native host rendering and native
presentation qualifications cannot substitute for that guest result.
