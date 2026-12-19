#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Actual Mesa texture/file oracle and translated CLI wiring; no guest OS boot."""
import hashlib
import json
import os
from contextlib import nullcontext
from pathlib import Path
import subprocess
import sys
import tempfile
from linux_replay_cli import image


def verify(directory):
    root = directory / "normal"
    metadata = sorted(root.glob("*.json"))
    assert len(metadata) == 5, metadata
    for path in metadata:
        entry = json.loads(path.read_text())
        rgba = path.with_suffix(".rgba").read_bytes()
        assert len(rgba) == entry["bytes"]
        assert hashlib.sha256(rgba).hexdigest() == entry["sha256"]
        assert entry["software_control"] and not entry["physical_output"]
        assert entry["row_order"] == "unmodified-glReadPixels"
        assert entry["cursor_composited"] is False
    first = json.loads((root / "scanout-0000000001.json").read_text())
    second = json.loads((root / "scanout-0000000002.json").read_text())
    latest = json.loads((root / "scanout-latest.json").read_text())
    assert first["virgl_flags"] == 1 and second["virgl_flags"] == latest["virgl_flags"] == 0
    assert first["source"] == second["source"] == [8, 4, 32, 24]
    assert first["gl_read_rectangle"] == [8, 36, 32, 24]
    assert second["gl_read_rectangle"] == [8, 4, 32, 24]
    assert second["damage"] == latest["damage"] == [9, 8, 2, 3]
    assert latest["sequence"] == 3 and latest["archived"] is False
    events = [json.loads(line) for line in (root / "events.jsonl").read_text().splitlines()]
    moves = [entry for entry in events if entry["event"] == "cursor-state"]
    assert len(moves) == 3 and moves[1]["position_u32"] == [4294967295, 0]
    assert events[-1]["event"] == "close" and events[-1]["frames"] == 3
    assert events[-1]["cursor_images"] == 1 and events[-1]["failed"] is False
    assert (directory / "write-failure" / "scanout-latest.rgba.partial").read_bytes() == b"preserve"
    assert not list((directory / "bounds-failure").glob("*.rgba"))
    for number, format_id in ((1, 67), (2, 1)):
        path = directory / "virtio" / ("scanout-%010d.json" % number)
        entry = json.loads(path.read_text())
        assert entry["virgl_format"] == format_id and entry["virgl_flags"] == 1
        assert entry["gl_read_rectangle"] == [8, 36, 32, 24]
        assert hashlib.sha256(path.with_suffix(".rgba").read_bytes()).hexdigest() == entry["sha256"]


def main():
    assert len(sys.argv) in (3, 4)
    test, runner = (str(Path(value).resolve()) for value in sys.argv[1:3])
    environment = dict(os.environ, LIBGL_ALWAYS_SOFTWARE="1", GALLIUM_DRIVER="llvmpipe",
                       LP_NUM_THREADS="1", MESA_SHADER_CACHE_DISABLE="true")
    if len(sys.argv) == 4:
        saved = Path(sys.argv[3]).resolve()
        saved.mkdir()
        location = nullcontext(str(saved))
    else:
        location = tempfile.TemporaryDirectory(prefix="skr-software-output-")
    with location as temporary:
        root = Path(temporary)
        result = subprocess.run([test, str(root)], env=environment, capture_output=True, timeout=50)
        sys.stdout.buffer.write(result.stdout); sys.stderr.buffer.write(result.stderr)
        assert result.returncode == 0, result
        verify(root)
        kernel, initrd = root / "synthetic", root / "initrd"
        kernel.write_bytes(image()); initrd.write_bytes(b"I")
        args = [runner, str(kernel), str(initrd), "32", "100", "reference"]
        baseline = subprocess.run(args, env=environment, capture_output=True, timeout=20)
        assert baseline.returncode == 3 and baseline.stdout == b"cI" and b"software-output" not in baseline.stderr
        capture = root / "cli-capture"
        selected = subprocess.run(args + ["--gpu-virgl=gl", "--gpu-software-test",
                                  "--gpu-output=software-rgba:64x64:2:" + str(capture)],
                                  env=environment, capture_output=True, timeout=30)
        sys.stderr.buffer.write(selected.stderr)
        assert selected.returncode == 3 and selected.stdout == b"cI", selected
        assert b"connected-scanouts=1" in selected.stderr
        events = [json.loads(line) for line in (capture / "events.jsonl").read_text().splitlines()]
        assert events[0]["event"] == "open" and events[-1]["event"] == "close"
        assert events[-1]["frames"] == 0 and not list(capture.glob("*.rgba"))
        refused = subprocess.run(args + ["--gpu-virgl=gl", "--gpu-software-test",
                                 "--gpu-output=software-rgba:64x64:2:" + str(capture)],
                                 env=environment, capture_output=True, timeout=30)
        assert refused.returncode == 2 and not refused.stdout
        assert b"Cannot open explicitly selected native GPU output" in refused.stderr
        unapproved = root / "without-software-flag"
        refused = subprocess.run(args + ["--gpu-virgl=gl",
                                 "--gpu-output=software-rgba:64x64:2:" + str(unapproved)],
                                 env=environment, capture_output=True, timeout=30)
        assert refused.returncode == 2 and not refused.stdout
        assert b"software_device_rejected" in refused.stderr or b"software_renderer_rejected" in refused.stderr
        assert not list(unapproved.glob("*.rgba"))
        assert kernel.read_bytes() == image() and initrd.read_bytes() == b"I"
    print("Software capture SHA256 oracle and translated CLI: default unchanged, actual sink selected, existing directory refused PASS")


if __name__ == "__main__":
    main()
