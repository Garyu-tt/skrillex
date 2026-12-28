#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build and read a cycle benchmark of the database's rules.

    measure.py build rules.json bench        cross-compile the benchmark
    ./bench > cycles.txt                     on the target (perf events)
    measure.py read rules.json cycles.txt    record the results in the database

Both sides of a rule run in the same loop: the sequence, then identical code
that folds every live value into one register and feeds it back into an input,
so that a longer dependency chain costs what it would cost."""
import json
import pathlib
import subprocess
import sys
import tempfile

import model

CC = "aarch64-linux-gnu-gcc"
COPIES, ITERATIONS, REPEATS = 8, 200000, 15


def body(code, live, feed):
    out = []
    for _ in range(COPIES):
        out += [model.show(i) for i in code]
        for r in live:
            out += ["cset x15, eq", "add x14, x14, x15"] if r == model.FLAGS else \
                   [f"add x14, x14, x{r}"]
        out += ["and x15, x14, #1", f"add x{feed}, x{feed}, x15"]
    return out


def build(rules, target):
    out = [".text"]
    for n, rule in enumerate(rules):
        code = rule["_code"]
        written, feed = set(), 0
        for ins in code:
            inputs = sorted(model.reads(ins) - written - {model.FLAGS})
            if inputs:
                feed = inputs[0]
                break
            written |= model.writes(ins)
        for side, sequence in enumerate((code, rule["_replacement"])):
            out += [".balign 64", f"f{n}_{side}:"]
            out += ["mov x13, x0", "mov x14, #0"]  # before x0 is given its value
            out += [f"mov x{r}, #{r * 37 + 11}" for r in range(12)]
            out += [".balign 64", "1:"]
            out += body(sequence, rule["_live"], feed)
            out += ["sub x13, x13, #1", "cbnz x13, 1b", "mov x0, x14", "ret"]
    out += [".data", ".balign 8", ".globl table", "table:"]
    out += [f".quad f{n}_{s}" for n in range(len(rules)) for s in (0, 1)]
    main = """#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>
extern uint64_t (*table[])(uint64_t);
int main(void) {
    struct perf_event_attr a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a, a.type = PERF_TYPE_HARDWARE, a.config = PERF_COUNT_HW_CPU_CYCLES;
    a.exclude_kernel = 1, a.exclude_hv = 1;
    const int fd = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
    if (fd < 0) return perror("perf"), 1;
    for (int n = 0; n < %d; ++n) {
        uint64_t best = ~(uint64_t)0, before, after;
        for (int r = 0; r < %d; ++r) {
            if (read(fd, &before, 8) != 8) return 1;
            table[n](%d);
            if (read(fd, &after, 8) != 8) return 1;
            if (after - before < best) best = after - before;
        }
        printf("%%d %%.3f\\n", n, (double)best / %d / %d);
    }
    return 0;
}
""" % (2 * len(rules), REPEATS, ITERATIONS, ITERATIONS, COPIES)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        (tmp / "seq.s").write_text("\n".join(out) + "\n")
        (tmp / "main.c").write_text(main)
        subprocess.run([CC, "-O2", "-static", "-o", target, str(tmp / "main.c"),
                        str(tmp / "seq.s")], check=True)


def main():
    action, path, last = sys.argv[1:4]
    database = json.load(open(path))
    rules = database["rules"]
    if action == "build":
        build(rules, last)
        return
    cycles = dict(line.split() for line in open(last) if line[:1].isdigit())
    for n, rule in enumerate(rules):
        before, after = float(cycles[str(2 * n)]), float(cycles[str(2 * n + 1)])
        rule["measured_cycles"] = {"original": before, "replacement": after,
                                   "saved": round(before - after, 3),
                                   "where": "Nintendo Switch Lite, Cortex-A57, microbenchmark"}
    json.dump(database, open(path, "w"), indent=1)


if __name__ == "__main__":
    main()
