"""Run with the built efi-host and exported page-lifecycle PE as arguments."""
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def main(runner, control):
    image = control.read_bytes()
    pe = struct.unpack_from("<I", image, 60)[0]
    with tempfile.TemporaryDirectory() as directory:
        probe = Path(directory) / "input.efi"

        def check(status, message, kib=40):
            result = subprocess.run([runner, str(kib), probe], capture_output=True, text=True)
            assert result.returncode == status, result
            assert message in result.stdout + result.stderr, result

        probe.write_bytes(image)
        check(0, "EFI return 0x0")
        probe.write_bytes(image + bytes(512))
        check(0, "EFI return 0x0")
        # Enter on the second RX page, read R data, and store/read a RW word.
        multi = bytearray(0x1800)
        multi[:512] = image[:512]
        opt = pe + 24
        sections = opt + struct.unpack_from("<H", image, pe + 20)[0]
        struct.pack_into("<H", multi, pe + 6, 3)
        struct.pack_into("<I", multi, opt + 16, 0x2000)
        struct.pack_into("<I", multi, opt + 56, 0x5000)
        for i, (name, size, rva, raw, offset, flags) in enumerate([
            (b".text", 0x1013, 0x1000, 0x1200, 0x200, 0x60000020),
            (b".rdata", 4, 0x3000, 0x200, 0x1400, 0x40000040),
            (b".data", 4, 0x4000, 0x200, 0x1600, 0xc0000040),
        ]):
            struct.pack_into("<8sIIII12xI", multi, sections + 40*i,
                             name, size, rva, raw, offset, flags)
        multi[0x1200:0x1213] = bytes.fromhex(
            "8b 05 fa 0f 00 00 89 05 f4 1f 00 00 2b 05 ee 1f 00 00 c3")
        struct.pack_into("<I", multi, 0x1400, 123)
        probe.write_bytes(multi)
        check(0, "EFI return 0x0", 52)
        # Redirect the same store into the read-only section.
        struct.pack_into("<i", multi, 0x1208, 0x3000 - 0x200c)
        probe.write_bytes(multi)
        check(2, "after 1 instructions", 52)
        directory_path = Path(__file__).parent
        obj = probe.with_suffix(".o")
        binary = probe.with_suffix(".bin")
        for source, symbol, status, message in [
            ("entry_direction.S", "", 0, "EFI return 0x0"),
            ("loaded_headers.S", "", 0, "EFI return 0x0"),
            ("loaded_headers.S", "WRITE_HEADER", 2, "fault"),
            ("loaded_headers.S", "ENTER_HEADER", 2, "outside code"),
            ("loaded_headers.S", "ABOVE_HEADER", 2, "fault"),
        ]:
            args = ["--defsym", symbol + "=1"] if symbol else []
            subprocess.run(["as", "--64", *args, "-o", obj, directory_path / source], check=True)
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, binary], check=True)
            payload = binary.read_bytes()
            fixture = bytearray(image)
            section = pe + 24 + struct.unpack_from("<H", image, pe + 20)[0]
            raw_size, raw = struct.unpack_from("<II", image, section + 16)
            assert len(payload) <= raw_size
            struct.pack_into("<I", fixture, section + 8, len(payload))
            fixture[raw:raw + len(payload)] = payload
            probe.write_bytes(fixture)
            check(status, message)
        enlarged = bytearray(image)
        struct.pack_into("<I", enlarged, pe + 24 + 56, 12288)
        probe.write_bytes(enlarged)
        check(2, "SizeOfImage=12288 exceeds image budget=8192")
        probe.write_bytes(image[:pe + 24 + 58])
        check(2, "invalid EFI PE32+ header")
        with probe.open("wb") as out:
            out.truncate(64 * 1024 * 1024 + 1)
        check(2, "EFI file exceeds")


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
