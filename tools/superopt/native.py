# SPDX-License-Identifier: GPL-2.0-or-later
"""Run sequences on an AArch64 processor: registers r0..r11 are x0..x11."""
import subprocess

import model

CC = "aarch64-linux-gnu-gcc"
NREG = 12


def run(where, cases, runner):
    """cases: (code, twelve register values, nzcv); returns (registers, nzcv)."""
    sequences = {}
    for code, _, _ in cases:
        sequences.setdefault(tuple(code), len(sequences))
    out = [".text"]
    for code, n in sequences.items():
        # f(state): x12 holds the state; nothing else outside x0..x11 is used.
        out += [f"f{n}:", "mov x12, x0", "ldr x13, [x12, #96]", "msr nzcv, x13"]
        out += [f"ldp x{r}, x{r + 1}, [x12, #{8 * r}]" for r in range(0, NREG, 2)]
        out += [model.show(i) for i in code]
        out += [f"stp x{r}, x{r + 1}, [x12, #{8 * r}]" for r in range(0, NREG, 2)]
        out += ["mrs x13, nzcv", "str x13, [x12, #96]", "ret"]
    out += [".data", ".balign 8", ".globl table", "table:"]
    out += [f".quad f{n}" for n in range(len(sequences))]
    (where / "seq.s").write_text("\n".join(out) + "\n")
    (where / "main.c").write_text("""#include <stdio.h>
#include <stdint.h>
extern void (*table[])(uint64_t *);
int main(void) {
    unsigned n;
    while (scanf("%u", &n) == 1) {
        uint64_t s[13];
        unsigned long long x;
        for (int i = 0; i < 13; ++i) {
            if (scanf("%llu", &x) != 1) return 1;
            s[i] = i == 12 ? x << 28 : x;
        }
        table[n](s);
        s[12] = s[12] >> 28 & 15;
        for (int i = 0; i < 13; ++i) printf("%llu ", (unsigned long long)s[i]);
        printf("\\n");
    }
    return 0;
}
""")
    exe = where / "native"
    subprocess.run([CC, "-O2", "-static", "-o", str(exe), str(where / "main.c"),
                    str(where / "seq.s")], check=True)
    text = "".join(f"{sequences[tuple(code)]} " + " ".join(map(str, registers)) + f" {nzcv}\n"
                   for code, registers, nzcv in cases)
    lines = subprocess.run(list(runner) + [str(exe)], input=text, capture_output=True,
                           text=True, check=True).stdout.split("\n")
    result = []
    for line in lines[:len(cases)]:
        v = [int(x) for x in line.split()]
        result.append((v[:NREG], v[NREG]))
    return result
