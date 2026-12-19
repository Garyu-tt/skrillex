# Original Ubuntu image: static graphics readiness

## Result and scope

The immutable image contains the selected standard virtio-gpu / Mesa VirGL /
Plasma Wayland stack. This audit found **no absent required component** in the
checked files, ELF dependencies, kernel module metadata or mandatory package
dependencies. It does not claim that KWin has started or that a guest frame has
been displayed.

The source is the existing 3 GiB image, not the live mutable disk:

`/srv/mirbi/memory/projects/p1-a6a743/stock-desktop-hosted-01/inputs/ubuntu-desktop.ext4`

- SHA-256: `32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202`
- Bytes: `3221225472`; VM inode `10297450`, device `2048`.
- Three independent read phases verified the full source hash before and after
  their reads; inode, mode, size, mtime and ctime also remained unchanged.
- The image was opened read-only with `O_NOFOLLOW`, pinned by file descriptor
  and read with `debugfs` without `-w`. There were no mounts, guest program
  executions, guest package operations or live disk accesses.
- Extraction and analysis used the separate VM directory
  `/srv/mirbi/memory/projects/p1-proshka-20261218/stock-graphics-audit-01`.

The machine-readable result is [summary.json](summary.json). The compressed raw
reports preserve file hashes, package data, ELF edges, command arguments and
the exact output of the read commands.

## Installed stack

| Component | Installed version | Observed role |
| --- | --- | --- |
| Plasma desktop/workspace/Wayland session | `4:5.27.12-0ubuntu0.1` | Desktop and selected session |
| KWin Wayland/common | `4:5.27.11-0ubuntu3` | Wayland compositor with DRM backend in `libkwin` |
| SDDM | `0.20.0-2ubuntu4.2` | Display manager and configured autologin |
| Xwayland | `2:23.2.6-1ubuntu0.8` | Installed dependency used by the KWin wrapper |
| Xorg core | `2:21.1.12-1ubuntu1.9` | X server, modesetting driver and glamor present |
| Mesa Gallium/DRI/EGL/GBM | `25.2.8-0ubuntu0.24.04.5` | VirGL, GLVND EGL provider and GBM backend |
| libdrm | `2.4.125-1ubuntu0.1~24.04.2` | DRM userspace interface |
| Qt Wayland | `5.15.13-1` | Qt Wayland platform plugins |
| systemd PAM/logind | `255.4-1ubuntu8.19` | Session setup and device access |
| dbus-user-session | `1.14.10-4ubuntu4.2` | User session bus |
| LLVM | `1:20.1.2-0ubuntu1~24.04.3` | Installed Gallium dependency |
| glibc | `2.39-0ubuntu8.8` | Guest C library |

These versions come from the image's corrected dpkg metadata parse, not from
current package repositories. The original status bytes hash to
`132a585766cecc7da6ed0590fcd8bc28208d9145dcbe9f63d381103451e695b2`.

### Mesa and compositor files

`/usr/lib/x86_64-linux-gnu/dri/virtio_gpu_dri.so` resolves to `libdril_dri.so`.
That ELF defines `__driDriverGetExtensions_virtio_gpu`. The actual Gallium
library is `libgallium-25.2.8-0ubuntu0.24.04.5.so`, SHA-256
`74a08df4f8e63b67f7500e996072a0d8f6c16359d0c04b10de765f8c6acb87dc`;
its compiled strings include `virgl`, `virtio_gpu`, the VirGL context error
and driver debug names. Both the DRI frontend and Gallium library match the
MD5 records shipped in the installed packages.

`libEGL_mesa.so.0` directly depends on that Gallium library. The GLVND vendor
file `50_mesa.json` selects `libEGL_mesa.so.0`. `libgbm.so.1` and
`gbm/dri_gbm.so` are present, as are the Qt Wayland EGL and generic platform
plugins. The small DRI frontend is therefore not evidence of a missing VirGL
driver. Mesa's [VirGL documentation](https://docs.mesa3d.org/drivers/virgl.html)
and [source tree guide](https://docs.mesa3d.org/sourcetree.html) describe this
standard guest driver family; they are background sources, while the file
observations above come from this image.

`libkwin.so.5.27.11`, SHA-256
`a8647f114a4876978b1f01603039033b0fb492bae5c00514b2bb79a0939843cc`,
contains the `KWin::DrmBackend` symbols, including initialization, device
selection and OpenGL backend creation, and references `gbm_create_device`.
The absence of an old separately named `kwin-wayland-backend-drm` package is
not a missing backend in this installed layout.

## Session path and permissions

`default.target` points to `graphical.target`; `display-manager.service` points
to the installed SDDM service. `/etc/X11/default-display-manager` is
`/usr/bin/sddm`, satisfying that service's `ExecStartPre` check.

The only file in `/etc/sddm.conf.d` is
`10-p1-software-control.conf`. Its complete settings are:

```ini
[Autologin]
User=p1
Session=plasmawayland.desktop
Relogin=false
```

The filename does not force software rendering. No `/etc/sddm.conf` or vendor
SDDM configuration directory was present at the checked paths. The selected
session file `/usr/share/wayland-sessions/plasmawayland.desktop` runs the
installed `plasma-dbus-run-session-if-needed` wrapper and
`/usr/bin/startplasma-wayland`; its `TryExec` path also exists. The wrapper
uses the installed `dbus-run-session` when no session bus address is available.

The installed systemd user unit chain is explicit:

- `plasma-workspace-wayland.target` requires `plasma-workspace.target` and
  `plasma-kwin_wayland.service`.
- The KWin service executes `/usr/bin/kwin_wayland_wrapper --xwayland`.
  `/usr/bin/kwin_wayland` and `/usr/bin/Xwayland` are installed executables.
- `plasma-workspace.target` requires `plasma-core.target`; the latter wants
  `plasma-plasmashell.service`, whose command is `/usr/bin/plasmashell --no-respawn`.
- The `plasma-workspace.service` symlink to `plasma-kcminit.service` matches the
  latter's own `Alias=plasma-workspace.service` installation declaration.

The `p1` account has UID/GID 1000, home `/home/p1`, shell `/bin/bash`, and
memberships in `video`, `render` and `input`. The SDDM PAM configuration
includes `common-session`, which calls `pam_systemd.so`; that module and its
ELF dependencies are present. Image udev rules assign DRM groups, tag
`card*`/`renderD*` for user access, and tag DRM cards as seat masters.

No renderer-forcing settings were found in the checked SDDM files,
`/etc/environment`, the p1 shell profiles, environment directories or Plasma
environment hooks. `/home/p1/.config`, `.pam_environment` and `/etc/ld.so.preload`
were absent; the inspected PAM environment file contains comments only.
These are static configuration observations, not an observation of the final
environment of a running KWin process.

The legacy X11 session file also exists, but it is not selected. `kwin-x11`
and `dbus-x11` are absent; neither is an identified blocker for this configured
Wayland path, which already has KWin Wayland, Xwayland and the user D-Bus path.

## Kernel and module metadata

The image's `config-6.8.0-151-generic` has `CONFIG_DRM=y`,
`CONFIG_DRM_KMS_HELPER=y`, `CONFIG_DRM_GEM_SHMEM_HELPER=y`,
`CONFIG_DRM_VIRTIO_GPU=m`, `CONFIG_DRM_VIRTIO_GPU_KMS=y`,
`CONFIG_VIRTIO_MMIO=y`, module Zstd decompression, VT console and evdev support.

The corresponding module directory contains:

| Module | Bytes | Metadata dependency |
| --- | ---: | --- |
| `virtio-gpu.ko.zst` | 48,967 | `virtio_dma_buf.ko.zst` |
| `virtio_dma_buf.ko.zst` | 2,506 | Present |
| `virtio_input.ko.zst` | 7,492 | No module dependency listed |

`modules.alias` maps virtio device `0x10` to `virtio_gpu` and `0x12` to
`virtio_input`. No virtio-gpu blacklist or replacement install command was
found in the inspected `/etc/modprobe.d` files. This demonstrates that the
image contains the module and lookup metadata; it does not demonstrate that
the running guest has loaded them or created DRM nodes.

## Verification and limits

The primary scan covers 229 ELF objects and 1,251 `DT_NEEDED` edges, resolving
the actual image's symlinks, loader cache and standard multiarch paths. Five
additional Xorg/PAM/Plasma plugin objects required two further libraries,
`libOpenGL.so.0` and `libpam_misc.so.0`; those were read and their dependencies
closed as well. **236 selected ELF objects** are represented in total, with
no absent seed object or unresolved dependency.

The package check follows `Depends` and `Pre-Depends`, including installed
alternatives and versioned virtual `Provides`. It covers **802 packages,
4,580 dependency groups and 761 distinct version comparisons**, with no
unsatisfied group. It does not require `Recommends` or `Suggests` to be installed.

**45 selected files** match the MD5 entries inside the installed dpkg metadata,
including KWin, libkwin, SDDM, Xwayland, the DRI frontend, Gallium, EGL and GBM.
These are integrity comparisons against metadata in the same image, not an
independent package-signature audit. SHA-256 values are retained separately.

The first analysis parser incorrectly appended continuation lines of an empty
`Conffiles:` field to the preceding field. Host `dpkg --compare-versions`
rejected the resulting malformed version, so no successful package result
was produced by that attempt. The original failing script and stderr are
preserved. `package_dependencies_v2.py` reparses the unchanged status bytes,
recognizes empty field headers and validates version syntax. Its corrected
package table and successful dependency result are authoritative. The primary
ELF/file scan was unaffected.

This audit deliberately does not execute guest ELF files or dynamic symbol
resolution. It is not exhaustive for every QML plugin or optional desktop
service. Actual module registration, VirGL capability negotiation, EGL context
creation, logind/PAM activation and KWin/Plasma startup remain runtime gates.
The hosted software capture process uses host llvmpipe for reproducibility;
its host environment is separate from the guest image and cannot establish
physical GPU acceleration. A guest frame and renderer evidence are still
required from the continuing full boot.

Run the saved-evidence verifier from the repository root:

```sh
python3 docs/evidence/p1-stock-graphics-readiness-20261218/verify_saved_evidence.py
```

It checks the artifact manifest, every saved debugfs stdout/stderr digest,
cross-report hashes, dependency closure and reported counts. Full re-reading
of the image is reproducible with the archived scripts in a fresh directory
containing the same immutable input; do not reuse their output directories.
For package results use `package_dependencies_v2.py`, not the preserved first
attempt. No runtime source, guest file, live plan or running process was changed
by this audit.
