#!/bin/sh
set -eu
# Split flag lists into words, but never expand them against the caller's cwd.
set -f

repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${1:-"$repo/build/linux-direct-runtime"}
# Keep a relative output beginning with a dash from becoming a tool option.
case "$out" in -*) out=./$out ;; esac
variant=${2:-standard}
cc=${CC:-aarch64-linux-gnu-gcc}
objcopy=${OBJCOPY:-aarch64-linux-gnu-objcopy}
nm=${NM:-aarch64-linux-gnu-nm}
readelf=${READELF:-aarch64-linux-gnu-readelf}

image=linux-direct-elf4
# Variant selection is authoritative; inherited private state must not change it.
progress_define=""
cache_mmu_define=""
native_define=""
cache_mmu_source=""
fixed_cache_define=""
# Preserve native source paths as individual arguments, including spaces.
set --
case "$variant" in
    standard) ;;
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
    cache-native|cache-native-fixed)
        image=linux-direct-elf4-native-v4
        progress_define=-DSKR_LINUX_DIRECT_PROGRESS=1
        cache_mmu_define=-DSKR_LINUX_DIRECT_CACHE_MMU=1
        native_define=-DSKR_LINUX_DIRECT_NATIVE=1
        cache_mmu_source="$repo/tools/exoboot/linux_direct_cache_mmu.c"
        set -- "$repo/source/aarch64_emit.c" "$repo/source/native_code.c"
        if [ "$variant" = cache-native-fixed ]; then
            image=linux-direct-elf4-native-fixed-cache
            fixed_cache_define="-DSKR_X64_NATIVE_FIXED_CACHE=1 -mno-outline-atomics"
        fi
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

if [ -n "${native_define:-}" ]; then
    defines="${progress_define:-}
${cache_mmu_define:-}
${native_define:-}
-DSKR_X64_NATIVE_BORROWED=1
-DSKR_X64_REFERENCE_BORROWED=1
-DSKR_X64_CACHE_ENTRIES=0
-DSKR_USIR_NO_HEAP=1
-DSKR_BLOCK_CACHE_NO_HEAP=1
-DSKR_NATIVE_CODE_BARE_METAL=1
-DSKR_NATIVE_CODE_BARE_METAL_BASE=0xb0400000u
-DSKR_NATIVE_CODE_BARE_METAL_BYTES=0x800000u
-DSKR_X64_NATIVE_EMITTER_ARENA_ALIGNMENT=0x1000u"
else
    defines="${progress_define:-}
${cache_mmu_define:-}
-DSKR_X64_CACHE_ENTRIES=0
-DSKR_X64_REFERENCE_BORROWED=1
-DSKR_X64_REFERENCE_ONLY=1
-DSKR_USIR_NO_HEAP=1
-DSKR_BLOCK_CACHE_NO_HEAP=1"
fi

# No allocator implementation or hosted C library is linked. Reference-only
# compilation removes the native and owning paths before the final link.
# shellcheck disable=SC2086
"$cc" ${CPPFLAGS:-} $defines \
  ${fixed_cache_define:-} \
  -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 \
  -I"$repo/include" -I"$repo/source" \
  -mcpu=cortex-a57 -O2 -std=c11 -Wall -Wextra -Werror -Wpedantic \
  -ffreestanding -fno-builtin -fpie -fvisibility=hidden \
  -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
  -mgeneral-regs-only -mstrict-align -fno-tree-vectorize \
  -ffunction-sections -fdata-sections -nostdlib -static -no-pie \
  -Wl,--build-id=none,--gc-sections \
  -Xlinker "-Map=$out/$image.map" \
  -Xlinker -T -Xlinker "$repo/tools/exoboot/linux_direct_runtime.ld" \
  "$repo/tools/exoboot/linux_direct_runtime.S" \
  "$repo/tools/exoboot/linux_direct_runtime.c" \
  ${cache_mmu_source:+"$cache_mmu_source"} \
  "$repo/source/linux_direct.c" \
  "$repo/source/linux_direct_runtime_abi.c" \
  "$repo/source/linux_bzimage.c" \
  "$repo/source/usir.c" \
  "$@" \
  "$repo/source/block_cache.c" \
  "$repo/source/x64_lift.c" \
  "$repo/source/x64_run.c" \
  "$repo/source/machine.c" \
  "$repo/source/x64_mmu.c" \
  "$repo/source/x64_lapic.c" \
  "$repo/source/x64_interrupt.c" \
  "$repo/source/x64_syscall.c" \
  "$repo/source/x64_cpuid.c" \
  -lgcc -o "$out/$image.elf"

if [ ! -f "$out/$image.elf" ] || [ -L "$out/$image.elf" ] ||
   [ ! -f "$out/$image.map" ] || [ -L "$out/$image.map" ]; then
    echo "compiler did not produce fresh ELF and map files" >&2
    exit 1
fi

if [ ! -s "$out/$image.elf" ] || [ ! -s "$out/$image.map" ]; then
    echo "compiler produced empty ELF or map file" >&2
    exit 1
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
# The linker entry is the global _start; a local text symbol is not evidence.
if ! printf '%s\n' "$entry_symbols" |
     grep -Eq '^0+ T _start$'; then
    echo "freestanding runtime entry is not fixed at offset zero" >&2
    exit 1
fi

# A zero-valued symbol alone does not certify the ELF header entry address.
elf_header=$(LC_ALL=C "$readelf" -hW "$out/$image.elf")
if ! printf '%s\n' "$elf_header" |
     grep -Eq '^[[:space:]]*Machine:[[:space:]]*AArch64[[:space:]]*if ! printf '%s\n' "$elf_header" |
     grep -Eq '^[[:space:]]*Entry point address:[[:space:]]*0x0+[[:space:]]*$'; then
    echo "freestanding runtime ELF header entry is not fixed at offset zero" >&2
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

if [ ! -f "$out/$image.bin" ] || [ -L "$out/$image.bin" ]; then
    echo "objcopy did not produce a fresh regular binary" >&2
    exit 1
fi

python3 - "$out" "$image" "$variant" "$publish" <<'PY'
from hashlib import sha256
from pathlib import Path
import os
import stat
import sys

out = Path(sys.argv[1])
image = sys.argv[2]
variant = sys.argv[3]
# Staged outputs must not alias an external inode or another artifact.
for name in (f"{image}.elf", f"{image}.map", f"{image}.bin"):
    info = (out / name).lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
        raise SystemExit(f"nonexclusive staged runtime artifact: {name}")
expected = 0x200000
# Read at most one byte beyond the slot, even if objcopy produces a huge file.
with (out / f"{image}.bin").open("rb") as stream:
    raw = stream.read(expected + 1)
if len(raw) > expected:
    raise SystemExit("raw runtime exceeds exact 2 MiB slot")
if len(raw) != expected:
    raise SystemExit(
        f"raw runtime is {len(raw)} bytes; exact 2 MiB slot is required"
    )
digest = sha256(raw).hexdigest()
receipt = "SHA256SUMS.linux-direct.txt" if variant == "standard" else \
    f"SHA256SUMS.{image}.txt"
prefix = "" if variant == "standard" else f"variant {variant}\n"
try:
    with (out / receipt).open("x", encoding="ascii") as stream:
        stream.write(f"{prefix}image-bytes {len(raw)}\nimage-sha256 {digest}\n")
except FileExistsError:
    raise SystemExit("staged runtime receipt already exists") from None
publish = Path(sys.argv[4])
# Each replacement is on the same filesystem; the receipt is published last.
names = (f"{image}.elf", f"{image}.map", f"{image}.bin", receipt)
for name in names:
    destination = publish / name
    try:
        mode = destination.lstat().st_mode
    except FileNotFoundError:
        continue
    if not stat.S_ISREG(mode):
        raise SystemExit(f"nonregular runtime publication destination: {destination}")
for name in names:
    os.replace(out / name, publish / name)
print(f"image-bytes {len(raw)}")
print(f"image-sha256 {digest}")
PY
; then
    echo "freestanding runtime ELF machine is not AArch64" >&2
    exit 1
fi
if ! printf '%s\n' "$elf_header" |
     grep -Eq '^[[:space:]]*Entry point address:[[:space:]]*0x0+[[:space:]]*$'; then
    echo "freestanding runtime ELF header entry is not fixed at offset zero" >&2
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

if [ ! -f "$out/$image.bin" ] || [ -L "$out/$image.bin" ]; then
    echo "objcopy did not produce a fresh regular binary" >&2
    exit 1
fi

python3 - "$out" "$image" "$variant" "$publish" <<'PY'
from hashlib import sha256
from pathlib import Path
import os
import stat
import sys

out = Path(sys.argv[1])
image = sys.argv[2]
variant = sys.argv[3]
# Staged outputs must not alias an external inode or another artifact.
for name in (f"{image}.elf", f"{image}.map", f"{image}.bin"):
    info = (out / name).lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_nlink != 1:
        raise SystemExit(f"nonexclusive staged runtime artifact: {name}")
expected = 0x200000
# Read at most one byte beyond the slot, even if objcopy produces a huge file.
with (out / f"{image}.bin").open("rb") as stream:
    raw = stream.read(expected + 1)
if len(raw) > expected:
    raise SystemExit("raw runtime exceeds exact 2 MiB slot")
if len(raw) != expected:
    raise SystemExit(
        f"raw runtime is {len(raw)} bytes; exact 2 MiB slot is required"
    )
digest = sha256(raw).hexdigest()
receipt = "SHA256SUMS.linux-direct.txt" if variant == "standard" else \
    f"SHA256SUMS.{image}.txt"
prefix = "" if variant == "standard" else f"variant {variant}\n"
try:
    with (out / receipt).open("x", encoding="ascii") as stream:
        stream.write(f"{prefix}image-bytes {len(raw)}\nimage-sha256 {digest}\n")
except FileExistsError:
    raise SystemExit("staged runtime receipt already exists") from None
publish = Path(sys.argv[4])
# Each replacement is on the same filesystem; the receipt is published last.
names = (f"{image}.elf", f"{image}.map", f"{image}.bin", receipt)
for name in names:
    destination = publish / name
    try:
        mode = destination.lstat().st_mode
    except FileNotFoundError:
        continue
    if not stat.S_ISREG(mode):
        raise SystemExit(f"nonregular runtime publication destination: {destination}")
for name in names:
    os.replace(out / name, publish / name)
print(f"image-bytes {len(raw)}")
print(f"image-sha256 {digest}")
PY
