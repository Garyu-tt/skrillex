#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${1:-"$repo/build/linux-direct-runtime"}
variant=${2:-standard}
cc=${CC:-aarch64-linux-gnu-gcc}
objcopy=${OBJCOPY:-aarch64-linux-gnu-objcopy}
nm=${NM:-aarch64-linux-gnu-nm}
readelf=${READELF:-aarch64-linux-gnu-readelf}

image=linux-direct-elf4
progress_define=
cache_mmu_define=
cache_mmu_source=
engine_flags=-DSKR_X64_REFERENCE_ONLY=1
set --
direct_source="$repo/source/linux_direct.c"
legacy_abi_source="$repo/source/linux_direct_runtime_abi.c"
case "$variant" in
    standard) ;;
    platform)
        image=linux-direct-platform14-v1
        direct_source="$repo/source/linux_direct_platform.c"
        ;;
    progress)
        image=linux-direct-elf4-progress
        progress_define=-DSKR_LINUX_DIRECT_PROGRESS=1
        ;;
    cache-mmu)
        image=linux-direct-elf4-cache-v3
        progress_define=-DSKR_LINUX_DIRECT_PROGRESS=1
        cache_mmu_define=-DSKR_LINUX_DIRECT_CACHE_MMU=1
        cache_mmu_source="$repo/tools/exoboot/linux_direct_cache_mmu.c"
        ;;
    profile16-virt|profile16-receiver)
        image=linux-direct16-a57-virt
        platform=-DSKR_LINUX_DIRECT16_VIRT=1
        if [ "$variant" = profile16-receiver ]; then
            image=linux-direct16-a57-receiver
            platform=-USKR_LINUX_DIRECT16_VIRT
            legacy_abi_source=
        fi
        direct_source="$repo/tools/exoboot/linux_direct16_runtime.c"
        progress_define=-DSKR_LINUX_DIRECT_PROGRESS=1
        cache_mmu_define=-DSKR_LINUX_DIRECT_CACHE_MMU=1
        cache_mmu_source="$repo/tools/exoboot/linux_direct_cache_mmu.c"
        engine_flags="-DSKR_LINUX_DIRECT16_ABI2=1 $platform
-DSKR_X64_SYSTEM_CANONICAL_PAIR
-DSKR_DIAGNOSTIC_TRACK_OS_XMM -DSKR_DIAGNOSTIC_ADVERTISE_PARTIAL_X87
-DSKR_X64_NATIVE_BORROWED=1 -DSKR_X64_NATIVE_FIXED_CACHE=1
-DSKR_NATIVE_CODE_BARE_METAL=1 -DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u
-DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u
-DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u -mno-outline-atomics"
        set -- -I"$repo/tools/linux" \
          "$repo/tools/exoboot/linux_direct16_session.c" \
          "$repo/tools/linux/replay_system.c" \
          "$repo/source/linux_direct16_abi.c" "$repo/source/linux_direct16_layout.c" \
          "$repo/source/linux_direct16_boot.c" "$repo/source/linux_direct16_report.c" \
          "$repo/source/x64_pic8259.c" "$repo/source/x64_pit8254.c" \
          "$repo/source/x64_uart16550.c" "$repo/source/x64_rtc.c" "$repo/source/x64_pci_config.c" \
          "$repo/source/aarch64_emit.c" "$repo/source/native_code.c"
        ;;
    *)
        echo "unknown linux-direct runtime variant: $variant" >&2
        exit 2
        ;;
esac

# Build in a fresh directory so successful-but-no-output tools cannot reuse
# stale artifacts. Publish only after all inspection and size checks succeed.
mkdir -p "$out"
publish=$out
out=$(mktemp -d "$publish/.$image.XXXXXX")
trap 'rm -rf -- "$out"' 0
trap 'exit 1' HUP INT TERM

defines="${progress_define:-}
${cache_mmu_define:-}
-DSKR_X64_CACHE_ENTRIES=0
-DSKR_X64_REFERENCE_BORROWED=1
$engine_flags
-DSKR_USIR_NO_HEAP=1
-DSKR_BLOCK_CACHE_NO_HEAP=1"

# The receiver is deliberately relocatable. There is no board owner in this
# tree, so it must never reach the image linker or the raw slot publisher.
if [ "$variant" = profile16-receiver ]; then
    layout=-r
    set -- "$@" -Wl,-u,_start
    artifact=$image.o
else
    layout="-Wl,-T,$repo/tools/exoboot/linux_direct_runtime.ld"
    artifact=$image.elf
fi

# No allocator or hosted library is linked. Both ABI2 variants use Fixed128.
# shellcheck disable=SC2086
"$cc" ${CPPFLAGS:-} $defines \
  -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 \
  -I"$repo/include" -I"$repo/source" \
  -mcpu=cortex-a57 -O2 -std=c11 -Wall -Wextra -Werror -Wpedantic \
  -ffreestanding -fno-builtin -fpie -fvisibility=hidden \
  -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
  -mgeneral-regs-only -mstrict-align -fno-tree-vectorize \
  -ffunction-sections -fdata-sections -nostdlib -static -no-pie \
  -Wl,--build-id=none,--gc-sections \
  -Wl,-Map,"$out/$image.map" \
  "$layout" \
  "$repo/tools/exoboot/linux_direct_runtime.S" \
  "$repo/tools/exoboot/linux_direct_runtime.c" \
  ${cache_mmu_source:+"$cache_mmu_source"} \
  "$direct_source" "$@" \
  ${legacy_abi_source:+"$legacy_abi_source"} \
  "$repo/source/linux_bzimage.c" \
  "$repo/source/usir.c" \
  "$repo/source/block_cache.c" \
  "$repo/source/x64_lift.c" \
  "$repo/source/x64_run.c" \
  "$repo/source/machine.c" \
  "$repo/source/x64_mmu.c" \
  "$repo/source/x64_lapic.c" \
  "$repo/source/x64_interrupt.c" \
  "$repo/source/x64_syscall.c" \
  "$repo/source/x64_cpuid.c" \
  -lgcc -o "$out/$artifact"

if [ ! -f "$out/$artifact" ] || [ ! -f "$out/$image.map" ]; then
    echo "compiler did not produce fresh ELF and map files" >&2
    exit 1
fi

if [ "$variant" = profile16-receiver ]; then
    "$nm" -u "$out/$artifact" >"$out/undefined"
    LC_ALL=C sort -k2 "$out/undefined" >"$out/sorted"
    awk '{ print $1, $2 }' "$out/sorted" >"$out/actual"
    printf '%s\n' 'U __bss_end' 'U __bss_start' 'U skr_linux_direct16_platform_owns' >"$out/expected"
    diff -u "$out/expected" "$out/actual"
    "$nm" "$out/$artifact" >"$out/receiver.symbols"
    for symbol in _start linux_direct_runtime_main skr_linux_direct16_mmu_enable ld16_run_guest_verified; do
        grep -E " T $symbol\$" "$out/receiver.symbols"
    done
    if grep -Eq ' [TtWw] (ld16_run_guest|ld16_run_guest_storage|ld16_virt_spans)$' "$out/receiver.symbols"; then
        echo "unexpected unverified runner or virt map in receiver" >&2
        exit 1
    fi
    # Unlike mv, os.replace never interprets the destination as a directory.
    # Check both paths before replacing either existing artifact.
    python3 - "$out" "$publish" "$image.map" "$artifact" <<'PYRECEIVER'
from pathlib import Path
import os
import sys

source, destination = map(Path, sys.argv[1:3])
names = sys.argv[3:]
for name in names:
    if (destination / name).is_dir():
        raise SystemExit(f"receiver publication path is a directory: {name}")
for name in names:
    os.replace(source / name, destination / name)
PYRECEIVER
    echo "ABI2 receiver object only. Requires independent platform ownership and the runtime linker script."
    exit 0
fi

undefined=$("$nm" -u "$out/$image.elf")
if [ -n "$undefined" ]; then
    echo "freestanding runtime has undefined symbols:" >&2
    echo "$undefined" >&2
    exit 1
fi

# Capture inspector output only after successful execution. POSIX sh has no
# pipefail; a failing producer must not look like an empty inspection.
symbols=$("$nm" -a "$out/$image.elf")
if printf '%s\n' "$symbols" |
   grep -Eq '[[:space:]](malloc|calloc|realloc|free|printf|fprintf|abort)$'; then
    echo "freestanding runtime retained an allocator or hosted-libc symbol" >&2
    exit 1
elif [ "$?" -ne 1 ]; then
    echo "freestanding runtime symbol inspection failed" >&2
    exit 1
fi

if printf '%s\n' "$symbols" |
   grep -Eq '[[:space:]](skr_native_code_prepare_machine|skr_native_code_execute_prepared_machine|skr_native_code_release|skr_usir_fold_constants|skr_usir_eliminate_dead_values)$'; then
    echo "freestanding runtime retained a prepared or optimizer symbol" >&2
    exit 1
elif [ "$?" -ne 1 ]; then
    echo "freestanding runtime symbol inspection failed" >&2
    exit 1
fi

entry_symbols=$("$nm" -n "$out/$image.elf")
if ! printf '%s\n' "$entry_symbols" |
     grep -Eq '^0+ [Tt] _start$'; then
    echo "freestanding runtime entry is not fixed at offset zero" >&2
    exit 1
fi

relocations=$("$readelf" -rW "$out/$image.elf")
if printf '%s\n' "$relocations" |
   grep -Eq 'R_AARCH64_[A-Z0-9_]+'; then
    echo "freestanding runtime retained relocations" >&2
    printf '%s\n' "$relocations" >&2
    exit 1
elif [ "$?" -ne 1 ]; then
    echo "freestanding runtime relocation inspection failed" >&2
    exit 1
fi

"$objcopy" -O binary "$out/$image.elf" "$out/$image.bin"

python3 - "$out" "$image" "$variant" "$publish" <<'PY'
from hashlib import sha256
from pathlib import Path
import os
import sys

out = Path(sys.argv[1])
image = sys.argv[2]
variant = sys.argv[3]
raw = (out / f"{image}.bin").read_bytes()
expected = 0x200000
if len(raw) != expected:
    raise SystemExit(
        f"raw runtime is {len(raw)} bytes; exact 2 MiB slot is required"
    )
digest = sha256(raw).hexdigest()
receipt = "SHA256SUMS.linux-direct.txt" if variant == "standard" else \
    f"SHA256SUMS.{image}.txt"
prefix = "" if variant == "standard" else f"variant {variant}\n"
(out / receipt).write_text(
    f"{prefix}image-bytes {len(raw)}\nimage-sha256 {digest}\n",
    encoding="ascii",
)
publish = Path(sys.argv[4])
# Each replacement is on the same filesystem; the receipt is published last.
for name in (f"{image}.elf", f"{image}.map", f"{image}.bin", receipt):
    os.replace(out / name, publish / name)
print(f"image-bytes {len(raw)}")
print(f"image-sha256 {digest}")
PY
