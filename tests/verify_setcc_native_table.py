#!/usr/bin/env python3
"""Verify the portable SETcc truth table on a Linux x86-64 host.

Optional maintainer check: python3 tests/verify_setcc_native_table.py
Requires a native C compiler (CC, default cc). No target/Switch dependency.
"""
import os
import platform
import re
import shlex
import subprocess
import tempfile
from pathlib import Path


def main():
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        raise SystemExit("Requires Linux x86-64")
    source = Path(__file__).with_name("regression.c").read_text(encoding="utf-8")
    match = re.search(r"static const uint16_t truth\[32\]\s*=\s*\{([^}]+)\}", source)
    if not match:
        raise SystemExit("SETcc table not found")
    expected = [int(item.strip(), 0) for item in match[1].split(",") if item.strip()]
    if len(expected) != 32 or any(not 0 <= item <= 0xffff for item in expected):
        raise SystemExit("Invalid SETcc table")
    conditions = "o no b ae e ne be a s ns p np l ge le g".split()
    # System V ABI: RDI = requested flags, RSI = output buffer, RDX = flag snapshots.
    # No compiler-managed stack/red-zone access inside the assembly routine.
    assembly = ".text\n.globl native_setcc\n.type native_setcc,@function\nnative_setcc:\n"
    assembly += " pushfq\n popq %rax\n pushq %rdi\n popfq\n pushfq\n popq (%rdx)\n"
    assembly += "".join(f" set{cc} {i}(%rsi)\n" for i, cc in enumerate(conditions))
    assembly += " pushfq\n popq 8(%rdx)\n pushq %rax\n popfq\n ret\n.section .note.GNU-stack,\"\",@progbits\n"
    driver = r'''#include <stdio.h>
extern void native_setcc(unsigned long flags, unsigned char *out, unsigned long *snapshots);
int main(void) {
    const unsigned positions[] = {6, 7, 0, 11, 2, 4, 10};
    for (unsigned seed = 0; seed < 128; ++seed) {
        unsigned long flags = 0x202;
        for (unsigned i = 0; i < 7; ++i)
            flags |= (unsigned long)((seed >> i) & 1u) << positions[i];
        unsigned char out[16];
        unsigned long snapshots[2];
        native_setcc(flags, out, snapshots);
        const unsigned long mask_flags = 0xcd5ul; /* ZF,SF,CF,OF,PF,AF,DF */
        if ((snapshots[0] & mask_flags) != (flags & mask_flags) ||
            (snapshots[1] & mask_flags) != (flags & mask_flags)) {
            fprintf(stderr, "seed %u: requested %lx, before %lx, after %lx\n",
                    seed, flags, snapshots[0], snapshots[1]);
            return 1;
        }
        unsigned mask = 0;
        for (unsigned i = 0; i < 16; ++i) {
            if (out[i] > 1) return 1;
            mask |= (unsigned)out[i] << i;
        }
        printf("%04x\n", mask);
    }
    return 0;
}
'''
    with tempfile.TemporaryDirectory(prefix="skrillex-setcc-") as temp:
        root = Path(temp)
        (root / "native.S").write_text(assembly, encoding="utf-8")
        (root / "driver.c").write_text(driver, encoding="utf-8")
        exe = root / "oracle"
        subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
            "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
            str(root / "driver.c"), str(root / "native.S"), "-o", str(exe),
        ], check=True)
        actual = [int(line, 16) for line in subprocess.check_output([exe], text=True).splitlines()]
    if len(actual) != 128:
        raise SystemExit(f"Expected 128 rows, got {len(actual)}")
    for seed, mask in enumerate(actual):
        if mask != expected[seed & 31]:
            raise SystemExit(f"seed {seed}: native {mask:04x}, table {expected[seed & 31]:04x}")
    print("SETcc native table: 2048 predicates and 256 flag snapshots PASS (128 flag combinations)")


if __name__ == "__main__":
    main()
