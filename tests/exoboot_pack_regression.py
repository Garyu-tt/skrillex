#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
import importlib.util
from pathlib import Path
spec = importlib.util.spec_from_file_location("packer", Path(__file__).resolve().parents[1] / "tools/exoboot/pack_launcher.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
raw = bytes(range(17))
p = m.pack(raw)
assert p[:len(raw)] == raw and p[17:32] == bytes(15)
assert len(p) == 176 and p[-144:] == b"SKRHAND1\x01\x00\x00\x00" + bytes(132)
assert len(m.pack(bytes(m.MAX_PAYLOAD-144))) == m.MAX_PAYLOAD
for bad in (b"", b"\x7fELF", b"MZ", bytes(16)+b"NRO0", p, bytes(m.MAX_PAYLOAD-143)):
    try:
        m.pack(bad)
    except ValueError:
        continue
    raise AssertionError("invalid launcher accepted")
print("Exoboot launcher packaging: PASS")
