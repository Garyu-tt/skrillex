"""Run with the same two package files as debian_grub_preflight.py."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from debian_grub_preflight import SECTIONS, check_layout


def main(image, ca, map_only=False, large_arena=False, first_entry=False):
    data = bytearray(image.read_bytes())
    check_layout(data)
    table = 128 + 24 + 240
    for index, (name, start, _) in enumerate(SECTIONS):
        overlap = data.copy()
        struct.pack_into("<I", overlap, table+40*index+20, start-8)
        try:
            check_layout(overlap)
        except ValueError as error:
            assert name.decode() in str(error)
        else:
            raise AssertionError("overlapping file range accepted")
    trailer = data.copy()
    struct.pack_into("<I", trailer, 128+24+144, 0x28eff8)
    try:
        check_layout(trailer)
    except ValueError as error:
        assert "certificate table" in str(error)
    else:
        raise AssertionError("certificate overlap accepted")
    tool = Path(__file__).with_name("debian_grub_preflight.py")
    command = [sys.executable, tool]
    if first_entry:
        command.append("--first-entry")
    elif map_only or large_arena:
        command.append("--large-arena" if large_arena else "--map-only")
    valid = subprocess.run([*command, image, ca], check=True, timeout=20,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(valid.stdout, end="")
    if map_only or large_arena:
        assert "6 regions, 2682880/2682880 bytes, entry 0x11000 RX" in valid.stdout
    if first_entry:
        assert "Entry service boundary: OpenProtocol (not dispatched)" in valid.stdout
        assert ("OpenProtocol input observation: loaded-image=1 image-handle=1 image-agent=1 "
                "controller-null=1 interface-writable=1 attributes=0x2") in valid.stdout
        assert "Entry stop: retired=55 RIP=0x6003 outside image code" in valid.stdout
    if large_arena:
        assert "8192 pages allocated, 16 more allocated" in valid.stdout
    with tempfile.TemporaryDirectory() as temp:
        damaged = Path(temp) / "changed.efi"
        data[0x1000] ^= 1
        damaged.write_bytes(data)
        result = subprocess.run([*command, damaged, ca], timeout=20,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(result.stdout, end="")
        assert result.returncode == 1 and "Signature verification failed" in result.stdout
        assert "Entry stop:" not in result.stdout
        assert "OpenProtocol input observation:" not in result.stdout
        assert "Preflight passed" not in result.stdout
        assert "Physical image map:" not in result.stdout


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("ca", type=Path)
    parser.add_argument("--map-only", action="store_true")
    parser.add_argument("--large-arena", action="store_true", help="inspect with an independently backed 8208-page arena")
    parser.add_argument("--first-entry", action="store_true")
    args = parser.parse_args()
    main(args.image, args.ca, args.map_only, args.large_arena, args.first_entry)
