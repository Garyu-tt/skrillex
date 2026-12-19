#!/usr/bin/env python3
"""Verify preserved bytes and outcome boundaries; never execute or signal a guest."""
import hashlib
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent


def load(name):
    return json.loads((HERE / name).read_text())


def check(path, expected):
    data = path.read_bytes()
    assert len(data) == expected["bytes"], path
    assert hashlib.sha256(data).hexdigest() == expected["sha256"], path


def main():
    manifest = load("MANIFEST.json")
    for name, value in manifest["files"].items():
        path = Path(name)
        assert not path.is_absolute() and ".." not in path.parts
        check(HERE / path, value)
    final = load("final/run-01/result.json")
    assert final["source_commit"] == "f393c2468a791dbaf3c8d740eebcc2539623e246"
    assert final["source_tree"] == "a3a37993b2203f63f440b75341591e6fed73adf5"
    assert final["binary_sha256"] == "189588fae7a70306c105f5ec7202c60f575c502c223721259de92b939c9bab85"
    assert final["exit_code"] == -15 and final["stop_reason"] == "supervisor-signal"
    assert final["source_disk_unchanged"] and not final["full_kde_acceptance"]
    assert final["source_disk_final_sha256"] == final["mutable_disk_final"]["sha256"]
    assert final["source_disk_final_sha256"] == "32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202"
    for name, value in final["artifacts"].items():
        check(HERE / "final/run-01" / name, value)
    for name, value in final["capture_artifacts"].items():
        check(HERE / "final/capture" / name, value)
    serial = (HERE / "final/run-01/serial.log").read_bytes()
    tokens = [b"[  244.481454] watchdog:", b"[  265.285309] x86/mm: Checked W+X mappings: passed",
              b"[  265.792078] x86/mm: Checking user space page tables",
              b"[  292.481393] watchdog:", b"[  299.157454] x86/mm: Checked W+X mappings: passed",
              b"Run /init as init process", b"CPU ISA level is lower than required",
              b"Kernel panic - not syncing: Attempted to kill init! exitcode=0x00007f00"]
    locations = [serial.index(token) for token in tokens]
    assert locations == sorted(locations)
    assert b"ptdump_walk_user_pgd_level_checkwx" in serial and b"pti_finalize" in serial
    assert not list((HERE / "final/capture").glob("*.rgba"))
    sealed = load("observer/panic-seal-01/before-signal.json")
    assert not sealed["seed_read"] and not sealed["guest_modified"]
    assert not sealed["expanded_run_signalled"]
    action = load("observer/panic-seal-01/signal.json")
    assert action["sealed_before_signal"] and action["target_pid"] == 1414228
    assert action["target_starttime"] == "180264772"
    expanded = load("expanded/run-plan.json")
    started = load("expanded/run-01/started.json")
    assert expanded["source_commit"] == final["source_commit"]
    assert expanded["binary_sha256"] == final["binary_sha256"]
    assert not expanded["guest_files_modified"] and expanded["initrd_container_transformed"]
    assert not expanded["original_initrd_container_used"] and not expanded["physical_execution"]
    assert started["whole_guest_started"] and started["timeout_pid"] == 1514448
    assert started["timeout_starttime"] == "180591573"
    assert started["plan_sha256"] == hashlib.sha256((HERE / "expanded/run-plan.json").read_bytes()).hexdigest()
    initrd = load("expanded/inputs/initrd-expansion-manifest.json")
    assert initrd["input_sha256"] == "6877e6f862d7812c061b192add26ac849f6bd8ed00d15eececda9ba590d35863"
    assert initrd["output_sha256"] == "fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874"
    assert initrd["all_cpio_archive_bytes_and_order_preserved"]
    assert not initrd["guest_files_extracted_or_repacked"]
    print(f"PASS: {len(manifest['files'])} artifact hashes, guest-fatal/external-stop boundary, "
          "two completed W+X walks and distinct expanded-initrd run")


if __name__ == "__main__":
    main()
