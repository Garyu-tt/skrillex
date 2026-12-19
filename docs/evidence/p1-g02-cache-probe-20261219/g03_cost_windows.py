#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read only selected historical .stdout records. No console or HTTP access."""

import argparse
from datetime import datetime
from pathlib import Path
import json

from cache_probe import require
from static_elf_probe import CPIO, digest

IDENTITY = {
    "runner_pid": 24731, "runner_starttime": 16894479,
    "host_boot_id": "6c5e1d11-b4f9-4e8d-8a87-6da2f8c8ebe6",
    "start_utc": "2026-12-19T21:35:29Z",
}
CHECKS = [
    "/init", "/bin/busybox", "/p1/gpu-modules/virtio_dma_buf.ko",
    "/p1/gpu-modules/virtio-gpu.ko",
]


def sizes(image):
    require(digest(image) == CPIO, "changed cpio")
    offset = 0
    result = {}
    while image[offset:offset + 6] == b"070701":
        size = int(image[offset + 54:offset + 62], 16)
        name_len = int(image[offset + 94:offset + 102], 16)
        name = "/" + image[offset + 110:offset + 109 + name_len].decode()
        start = (offset + 110 + name_len + 3) & ~3
        if name in CHECKS:
            require(name not in result and size > 0, "bad fixture")
            result[name] = size
        offset = (start + size + 3) & ~3
    require(set(result) == set(CHECKS), "missing fixture")
    return result


def report(p0):
    folder = p0 / "p1-g03-prep-12-01" / "observation-loop-01"
    image = p0 / "p1-g02-prep-2645-01" / "initramfs-p1-stock-gpu-g02-diag.cpio"
    fixture = sizes(image.read_bytes())
    snapshots = {}
    expected = {54: 0, 55: 1, 56: 1, 57: 1, 58: 3, 59: 4}
    for i in [*expected, 68, 70, 79, 82]:
        raw = (folder / f"{i:03}.stdout").read_bytes()
        d = json.loads(raw)
        require(d["validated"] and d["expected_identity"] == IDENTITY
                and not d["terminal_fault_lines"], "invalid observation")
        counters = dict(s.split("=") for s in d["runtime_stats"].split()[1:])
        require(counters["final"] == counters["counter-overflow"] ==
                counters["accounting-fault"] == "0", "runtime error")
        lines = d["serial_tail"]
        if i in expected:
            markers = [line for line in lines if line in [p + ": OK" for p in CHECKS]]
            require(markers == [p + ": OK" for p in CHECKS[:expected[i]]], "marker order")
        snapshots[i] = {
            "utc": d["observed_utc"], "sha256": digest(raw),
            "retired": int(counters["retired"]), "calls": int(counters["calls"]),
        }
    checked = sum(fixture[n] for n in CHECKS[1:])
    batch = 3000920
    inner = snapshots[58]["retired"] - snapshots[55]["retired"]
    outer = snapshots[59]["retired"] - snapshots[54]["retired"]
    estimates = {}
    for name, count in (("inner", inner), ("midpoint", (inner + outer) // 2), ("outer", outer)):
        estimates[name] = {
            "observed_window_or_midpoint": count,
            "scaled_to_mib": round(count * 1048576 / checked),
            "scaled_to_six_elfs": round(count * batch / checked),
            "scaled_to_three_passes": round(count * batch * 3 / checked),
        }
    seconds = (datetime.fromisoformat(snapshots[82]["utc"]) -
               datetime.fromisoformat(snapshots[79]["utc"])).total_seconds()
    return {
        "scope": "Non-atomic snapshots. Inner/outer deltas are cadence estimates, not hard bounds.",
        "snapshots": snapshots, "fixture_sizes": fixture,
        "bytes_after_init": checked, "elf_batch_bytes": batch, "estimates": estimates,
        "post_checks_through_obs_068": snapshots[68]["retired"] - snapshots[59]["retired"],
        "rate_079_082": round((snapshots[82]["retired"] - snapshots[79]["retired"]) / seconds),
        "remaining_at_082": {"instructions": 8000000000 - snapshots[82]["retired"],
                             "calls": 1100000 - snapshots[82]["calls"]},
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("p0", type=Path)
    print(json.dumps(report(parser.parse_args().p0), indent=2))
