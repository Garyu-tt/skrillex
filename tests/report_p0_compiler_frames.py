#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Report GCC's reachable V2 frames, not an end-to-end stack certification."""

import re
import sys
from collections import defaultdict
from pathlib import Path

ENTRY = "skr_exoboot_p0_witness_v2"
INDIRECT = "__indirect_call"
NODE = re.compile(r'^node: \{ title: "([^"]+)" label: "((?:[^"\\]|\\.)*)"')
EDGE = re.compile(r'^edge: \{ sourcename: "([^"]+)" targetname: "([^"]+)"')
FRAME = re.compile(r'\\n(\d+) bytes \(([^)]+)\)$')


def collect(files):
    frames, edges = {}, defaultdict(set)
    for file in files:
        for line in file.read_text(encoding="utf-8").splitlines():
            if line.startswith("node:"):
                node = NODE.match(line)
                if node is None:
                    raise ValueError(f"unreadable node in {file.name}")
                name, label = node.groups()
                info = FRAME.search(label)
                if info:
                    if name in frames:
                        raise ValueError(f"ambiguous frame: {name}")
                    frames[name] = (int(info[1]), info[2])
            elif line.startswith("edge:"):
                edge = EDGE.match(line)
                if edge is None:
                    raise ValueError(f"unreadable edge in {file.name}")
                edges[edge[1]].add(edge[2])
    return frames, edges


def direct_frames(frames, edges):
    found = set()
    memo = {}
    active = set()

    # Explicit postorder DFS avoids the interpreter recursion limit on
    # long compiler call chains. Store only totals and the chosen successor
    # per node, rather than a copy of every suffix of the reported path.
    successor = {}
    stack = []

    def enter(name):
        if name in active:
            raise ValueError(f"cycle in reachable direct calls: {name}")
        frame = frames.get(name)
        if frame is None:
            raise ValueError(f"missing reachable frame: {name}")
        _, kind = frame
        if kind not in {"static", "dynamic,bounded"}:
            raise ValueError(f"no bounded compiler frame: {name} ({kind})")
        active.add(name)
        stack.append((name, iter(sorted(edges.get(name, ())))))

    enter(ENTRY)
    while stack:
        name, targets = stack[-1]
        target = next(targets, None)
        if target is not None:
            if target == INDIRECT:
                found.add(name)
            elif target not in memo:
                enter(target)
            continue

        # The old tuple ordering preferred the lexicographically larger
        # path for tied totals, including a nonempty zero-cost extension.
        extension, chosen = max(
            [(0, ())] + [(memo[t], (t,)) for t in edges.get(name, ())
                         if t != INDIRECT])
        successor[name] = chosen[0] if chosen else None
        memo[name] = frames[name][0] + extension
        active.remove(name)
        stack.pop()

    if found != {ENTRY}:
        raise ValueError("expected exactly the V2 platform-runner boundary")
    path = []
    name = ENTRY
    while name is not None:
        path.append(name)
        name = successor[name]
    return (memo[ENTRY], tuple(path)), len(memo)


def main(argv):
    try:
        frames, edges = collect([Path(p) for p in argv])
        (total, path), visited = direct_frames(frames, edges)
    except (OSError, ValueError) as exc:
        print(f"P0 compiler frame report refused: {exc}", file=sys.stderr)
        return 1
    print(f"V2_COMPILER_ENTRY_FRAME_BYTES={frames[ENTRY][0]}")
    print(f"V2_REPORTED_DIRECT_CHAIN_BYTES={total}")
    print(f"V2_REACHABLE_DIRECT_FUNCTIONS={visited}")
    print("V2_MAX_COMPILER_FRAME_CHAIN=" + " -> ".join(path))
    print("V2_INDIRECT_PLATFORM_RUNNER=EXCLUDED")
    print("V2_END_TO_END_STACK_BUDGET=NOT_MEASURED")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
