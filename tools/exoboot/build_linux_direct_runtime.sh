#!/bin/sh
set -eu
# Compiler option strings are word-split deliberately, never expanded as paths.
set -f

repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=${1:-"$repo/build/linux-direct-runtime"}
variant=${2:-standard}
requested_variant="$variant"
if [ "$variant" = cache-native-live ] || [ "$variant" = cache-native-timed ]; then variant=cache-native-profile; fi
cc=${CC:-aarch64-linux-gnu-gcc}
objcopy=${OBJCOPY:-aarch64-linux-gnu-objcopy}
nm=${NM:-aarch64-linux-gnu-nm}
readelf=${READELF:-aarch64-linux-gnu-readelf}

image=linux-direct-elf4
# Only the selected variant may set these internal compiler inputs.
progress_define=""
cache_mmu_define=""
native_define=""
cache_mmu_source=""
# Native source paths are separate argv entries, even in relocated checkouts.
set --
fixed_cache_define=""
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
    cache-native|cache-native-fixed|cache-native-profile)
        image=linux-direct-elf4-native-v4
        progress_define=-DSKR_LINUX_DIRECT_PROGRESS=1
        cache_mmu_define=-DSKR_LINUX_DIRECT_CACHE_MMU=1
        native_define=-DSKR_LINUX_DIRECT_NATIVE=1
        cache_mmu_source="$repo/tools/exoboot/linux_direct_cache_mmu.c"
        set -- "$repo/source/aarch64_emit.c" "$repo/source/native_code.c"
        if [ "$variant" = cache-native-fixed ] || [ "$variant" = cache-native-profile ]; then
            image=linux-direct-elf4-native-fixed-cache
            fixed_cache_define="-DSKR_X64_NATIVE_FIXED_CACHE=1 -mno-outline-atomics"
        fi
        if [ "$variant" = cache-native-profile ]; then
            image=linux-direct-elf4-native-profile
            fixed_cache_define="$fixed_cache_define -DSKR_X64_NATIVE_PROFILE=1"
        fi
        ;;
    *)
        echo "unknown linux-direct runtime variant: $variant" >&2
        exit 2
        ;;
esac

# Refuse invalid modes before touching the output path.
mkdir -p "$out"

if [ "$requested_variant" = cache-native-live ]; then
    image=linux-direct-elf4-native-live
    fixed_cache_define="$fixed_cache_define -DSKR_X64_NATIVE_PROFILE_LIVE=1"
    variant="$requested_variant"
fi

if [ "$requested_variant" = cache-native-timed ]; then
    image=linux-direct-elf4-native-timed
    fixed_cache_define="$fixed_cache_define -DSKR_X64_NATIVE_PROFILE_LIVE=1 -DSKR_X64_NATIVE_PROFILE_TIMED=1"
    variant="$requested_variant"
fi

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
  -Wl,-Map,"$out/$image.map" \
  -Wl,-T,"$repo/tools/exoboot/linux_direct_runtime.ld" \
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

undefined=$("$nm" -u "$out/$image.elf")
if [ -n "$undefined" ]; then
    echo "freestanding runtime has undefined symbols:" >&2
    echo "$undefined" >&2
    exit 1
fi

# Capture successful inspector output before interpreting it; POSIX sh has no pipefail.
symbols=$("$nm" -a "$out/$image.elf")
if printf '%s\n' "$symbols" |
   grep -Eq '[[:space:]](malloc|calloc|realloc|free|printf|fprintf|abort)$'; then
    echo "freestanding runtime retained an allocator or hosted-libc symbol" >&2
    exit 1
elif [ "$?" -ne 1 ]; then
    echo "freestanding runtime allocator symbol inspection failed" >&2
    exit 1
fi

if printf '%s\n' "$symbols" |
   grep -Eq '[[:space:]](skr_native_code_prepare_machine|skr_native_code_execute_prepared_machine|skr_native_code_release|skr_usir_fold_constants|skr_usir_eliminate_dead_values)$'; then
    echo "freestanding runtime retained a prepared or optimizer symbol" >&2
    exit 1
elif [ "$?" -ne 1 ]; then
    echo "freestanding runtime prepared symbol inspection failed" >&2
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

python3 - "$out" "$image" "$variant" <<'PY'
from hashlib import sha256
from pathlib import Path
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
print(f"image-bytes {len(raw)}")
print(f"image-sha256 {digest}")
PY
