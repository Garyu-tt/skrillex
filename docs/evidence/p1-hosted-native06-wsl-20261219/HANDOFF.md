# Hosted native06 fault-finding control

The active engineering lane is a bounded **hosted reference** execution on the
laptop's WSL Ubuntu. It has no physical Switch, USB or serial-device ownership.
It uses the same source tree as the running physical native06 S34, with the
existing experimental AMD64-v1 hosted CPUID profile. It is not a physical or KDE
acceptance result.

## Source and artifacts

- Local source commit: `ac1dd1c592bb4586727509f2f79e8b28d7e1bdc7`.
- Published equivalent commit: `e54aca180464a89d424a7fbc60101d88360feb44`.
- Source tree: `957c402c2a6c078a231cbe098126615c3d65257e`.
- Hosted runtime: `runtime/bin/ld16-amd64v1-probe`, 480536 bytes,
  SHA-256 `43b13d30a1ef9c114e240167a7bea937f1e4ab47e7ac2906036f3167d05d036b`.
- Local source archive and manifest are retained under this directory's
  `runtime/`. The archive SHA-256 is
  `2ae6322266540cfbff19284cc17b54ea8cc0df00084a961cdb54cec03e6724b6`.
- Laptop directory:
  `/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-hosted-native06-643a-01`.

The exact build and dependency archives were verified before extraction. All
49 dependency files were independently rehashed. The bundled loader resolves
the runtime, EGL Mesa and swrast DRI dependency closures entirely within the new
`deps/lib` tree. Runtime invocation uses the bundled loader explicitly with
`--inhibit-cache --library-path`. All inherited `LD_*` environment variables
are removed. `LIBGL_ALWAYS_SOFTWARE=1`, `GALLIUM_DRIVER=llvmpipe` and
`LP_NUM_THREADS=1` keep the hosted renderer within the intended software test.

The no-argument CLI control returned the expected exit 2 and usage, including
`--runtime-stats`. The original-loader CPUID and MSR controls and the new
page-fault continuation control passed on the build host; their exact stdout
and stderr are pinned in the hosted run plan. These are controls, not a claim
that the guest booted.

## Original guest input pins

| Input | Bytes | SHA-256 |
| --- | ---: | --- |
| `vmlinuz-6.8.0-151-generic` | 15128968 | `fc6f2a37b8dafff46ac1ff66361503b1f6eeab0e2df680447299235b7d6453be` |
| `initrd.img-6.8.0-151-generic` | 19657493 | `6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863` |
| Existing expanded CPIO | 38792704 | `fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874` |
| `ubuntu-desktop.ext4` | 3221225472 | `32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202` |
| `ubuntu-desktop.skrz` | 682305938 | `91d4da61021610118583bac9bd1509312ca8f84ee63f12e548abfc27f8467d5f` |

The kernel, root image and original initramfs remain unchanged. The already
existing losslessly expanded initramfs was reused from
`p1-runtime-probe-bbd0941-02/inputs/initrd.expanded.cpio`; no guest files were
extracted, repacked or patched by this lane. A new overlay is confined to
`inputs/ubuntu-desktop.cow` in the hosted directory.

## Bounded run and ownership

The supervisor requires WSL `MemAvailable` of at least 4 GiB, Windows free
physical memory of at least 4 GiB and at least 3 GiB free disk. Child limits:
1536 MiB guest RAM, 6 GiB address space, nice 19, 8 billion retired guest
instructions, 1.1 million calls, 7200 seconds wall time, 64 MiB per log, and
128 MiB maximum COW file. Capture is limited to the first 16 software RGBA
frames at 1280 by 720. The anonymous stdin pipe receives no guest commands;
the supervisor retains its write end only to prevent EOF.

The supervisor verifies every input and its own hash before creating the run
directory or overlay. The original disk and compressed base are held under
read-only shared locks and rehashed at completion. It preserves raw serial
and runner logs, exact argv and process mappings, observed markers, fixed
limits, exit status and source-unchanged results. It does not stop at `/init`
or a systemd line and does not automatically declare KDE acceptance.

The first supervisor attempt, PID 30057 / starttime 3438025, stopped **before
guest creation** because a detached WSL session lost the Windows interop socket
needed by its internal PowerShell memory query (`UtilAcceptVsock`, error 110).
The original plan, launch record and stdout/stderr remain intact; no `run-01`
or COW existed after that attempt.

The transport correction uses `run_hosted_probe_02.py`. After its complete
pin verification, it writes `run-admission-02-request.json`, then waits for a
fresh Windows-host response tied to the exact plan hash, PID, starttime, WSL
boot ID and nonce. It requires the response to be at most 15 seconds old and
retains the same 4 GiB physical-memory threshold. This avoids reliance on a
detached WSL interop socket. The second supervisor plan SHA-256 is
`8f2f5b040212eb202bfdbb12e8170bed1fa3f9824d60d3c5d61db72a10e285f7`, with 87
pinned files. Its launcher record is `launch-02.json`; logs are
`supervisor-02.stdout` and `supervisor-02.stderr`.

The second supervisor was launched at 2026-12-19T00:43:48Z as PID 30185,
starttime 3452982, WSL boot ID `099d7ab4-fe97-48db-b7f3-46d2128d2af7`.
This is a supervisor launch identity; consult `run-01/started.json` and the
checkpoint below for actual guest execution.

## Read-only observation

Run `python3 -I -B observe_probe_03.py` in the laptop directory. It does not
write guest inputs or manage physical hardware. It emits the current bounded
log tails, progress and process identity and appends an observation checkpoint.

Do not run a launch script again while its matching identity remains alive.
The bound belongs to the recorded supervisor and its exact child process group.
Only an actual `run-03/result.json` is a completed hosted run. A surviving
supervisor may still be verifying hashes before startup or after a runner exit.

Prelaunch records have been copied back to `evidence-prelaunch/` on the build
workspace. Actual-running checkpoints will be saved separately, with their
observation time and without implying the logs are final.

## Actual guest execution checkpoint

The second attempt also stopped before spawning a runner: DrvFS (`/mnt/c`)
rejects `mkfifo` with `ENOTSUP`. Its newly created, empty `run-01/` directory
and complete admission/launch/error records were preserved. The third attempt
uses an anonymous pipe, retaining an unwritten writer in the supervisor. Its
separate log directory is `run-03/`; there were no guest restarts.

Actual runtime startup was **2026-12-19T00:46:49Z**. Ownership:

- Supervisor PID 30771 / starttime 3466011.
- Timeout owner PID 30975 / starttime 3471098.
- Runtime PID 30976 / starttime 3471099.
- WSL boot ID: `099d7ab4-fe97-48db-b7f3-46d2128d2af7`.
- Active plan SHA-256:
  `9937ab8ff80cff239f24058feba9a6c65176d3e520c4f04d4d32324eb7828929`.
- All 91 pinned files reverified by the actual supervisor before startup.
- Fresh admission: WSL MemAvailable 7324876800 bytes; Windows free physical
  memory 4918546432 bytes.
- `/proc` confirms nice 19, address-space hard/soft limits 6442450944 bytes,
  exact loader/binary argv, and process identity surviving independent tool
  calls after launch.

At **2026-12-19T00:48:35Z**, the live checkpoint showed **104148932 retired guest
instructions, 12716 calls, RIP `ffffffff8188cc20`**, `accounting-fault=0` and
`native-blocks=0` (host reference execution). The unmodified kernel serial
reached memory initialization with `Memory: 1447044K/1572476K available`.
There was no terminal fault, `/init`, systemd or KDE marker at this checkpoint.
The new COW file was 134164480 bytes, below the 128 MiB limit. This is an active
probe, not a completed boot result.

Software EGL/virgl initialized successfully using llvmpipe (LLVM 19.1.7),
OpenGL 4.5 and Mesa 25.0.7. This is hosted software rendering and does not
demonstrate physical Switch GPU acceleration.

### Late dynamic dependencies

An actual process-map audit found three additional host libraries loaded by
late GL dispatch calls after the startup `--list` controls. The libc, loader,
Mesa, LLVM and other supplied dependencies remained in the pinned bundle; no
WSL libc was loaded. Nevertheless, the runtime is **not a completely bundled
dynamic dependency closure**, and the immutable prelaunch plan was not edited
to conceal that fact. The three host files were independently hashed and
preserved under `late-host-dependencies/` without changing the active process,
loader search path or input image:

| Late dependency | Bytes | SHA-256 |
| --- | ---: | --- |
| `libGL.so.1.7.0` | 538848 | `ef85065ae96bff373db8ed59e1f4a77191cae4411f3dd7128d14a4c34af18a18` |
| `libGLX.so.0.0.0` | 141464 | `0754505cc97c5c2251aebc10b5ab6ccbb9ad02d765bee07115bc9c09daf13002` |
| `libX11.so.6.4.0` | 1318648 | `badd43566333da97d916ab365c61227751d49cd5c0df5d49dabdbd67b8c6fd19` |

Their late discovery is a qualification limit of this hosted probe. A future
fresh candidate can include them in its prelaunch closure; the active run is
left undisturbed.

The copied running evidence snapshot is `evidence-running-01/`, containing
raw serial and runner log prefixes, all three plans/attempt records, memory
handshakes, exact process maps/argv and dynamic-dependency observation.
Its archive is 37282 bytes, SHA-256
`920042c61c42b6061fbf6ca1eae9e431bb05645806fcc8138252bb6dbe70a2a1`.
The snapshot manifest explicitly marks `closed_run=false`; final logs and the
post-run original-input rehash are still the supervisor's responsibility.

## Repository evidence bundle

The repository stores exact raw evidence in `archives/` to keep the review
small. `archives/manifest.json` pins each archive. The control archives retain
all earlier scripts, including both prelaunch refusals; the build archive
contains the exact source manifest and original-loader/MSR/PF control logs.
The running archive contains the snapshot manifest and raw log prefixes.
Extract these archives into a new review directory, never the active laptop
run directory. The uncompressed originals also remain in the workspace and
laptop paths recorded above.
