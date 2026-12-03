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

        def check(status, message, kib=40, extra=()):
            result = subprocess.run([runner, str(kib), probe, *extra], capture_output=True, text=True)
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
        asm = Path(__file__).with_name("loaded_headers.S")
        obj = probe.with_suffix(".o")
        binary = probe.with_suffix(".bin")
        for symbol, status, message in [
            ("TEXT", 0, "EFI ConOut: Hi\\u001b[\\u000d\\u000a" + "\n"),
            ("FILE", 0, "EFI return 0x0"),
            ("ROOT_READ", 0, "EFI return 0x0"),
            ("FILE_INFO", 0, "EFI return 0x0"),
            ("FILE_POSITION", 0, "EFI return 0x0"),
            ("HANDLE", 0, "EFI return 0x0"),
            ("BLOCK", 0, "EFI return 0x0"),
            ("POOL", 0, "key=3"),
            ("LARGE", 0, "EFI return 0x0"),
            ("UPPER", 0, "EFI return 0x0"),
            ("MAX_ADDRESS", 0, "EFI return 0x0"),
            ("", 0, "EFI return 0x0"),
            ("WRITE_HEADER", 2, "fault"),
            ("ENTER_HEADER", 2, "outside code"),
            ("ABOVE_HEADER", 2, "fault"),
        ]:
            source = asm.with_name("max_address.S") if symbol in ("UPPER", "LARGE", "MAX_ADDRESS") else asm
            if symbol in ("FILE", "FILE_POSITION", "FILE_INFO", "ROOT_READ"):
                source = asm.with_name("file_read.S")
            if symbol == "HANDLE":
                source = asm.with_name("disk_handle.S")
            if symbol == "BLOCK":
                source = asm.with_name("block_read.S")
            if symbol == "TEXT":
                source = asm.with_name("output.S")
            if symbol == "POOL":
                source = asm.with_name("pool.S")
            args = ["--defsym", symbol + "=1"] if symbol else []
            subprocess.run(["as", "--64", *args, "-o", obj, source], check=True)
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, binary], check=True)
            payload = binary.read_bytes()
            fixture = bytearray(image)
            section = pe + 24 + struct.unpack_from("<H", image, pe + 20)[0]
            raw_size, raw = struct.unpack_from("<II", image, section + 16)
            if symbol in ("FILE_POSITION", "FILE_INFO", "ROOT_READ", "HANDLE"):
                # Two file sectors, still within the original RX guest page.
                assert raw + raw_size == len(fixture) and raw_size == 512
                raw_size = 1024
                fixture.extend(bytes(512))
                struct.pack_into("<I", fixture, section + 16, raw_size)
                struct.pack_into("<I", fixture, pe + 24 + 4, raw_size)
            assert len(payload) <= raw_size
            struct.pack_into("<I", fixture, section + 8, len(payload))
            fixture[raw:raw + len(payload)] = payload
            probe.write_bytes(fixture)
            if symbol == "LARGE":
                # 8208 RAM pages, 7 fixed pages, 16 extra leaves and a 2-page PE.
                check(2, "exceeds image budget", 32928, ("8208", "65536"))
                check(status, message, 32932, ("8208", "65536"))
            elif symbol == "UPPER":
                check(2, "exceeds image budget", 288, ("64",))
                check(status, message, 292, ("64",))
                check(2, "arena must contain", 296, ("65",))
            elif symbol == "MAX_ADDRESS":
                check(2, "exceeds image budget", 56, ("6",))
                check(status, message, 60, ("6",))
            else:
                check(status, message)
        # A return that retires exactly at the limit must still count as success.
        section = pe + 24 + struct.unpack_from("<H", image, pe + 20)[0]
        raw = struct.unpack_from("<I", image, section + 20)[0]
        fixture = bytearray(image)
        fixture[raw:raw+3] = bytes.fromhex("31 c0 c3")
        probe.write_bytes(fixture)
        check(2, "budget 1 exhausted after 1 instructions at 0x11002", extra=("1", "1"))
        check(0, "EFI return 0x0", extra=("1", "2"))
        fixture[raw:raw+2] = bytes.fromhex("eb fe")
        probe.write_bytes(fixture)
        check(2, "budget 4096 exhausted after 4096 instructions at 0x11000")
        check(2, "budget 4100 exhausted after 4100 instructions at 0x11000", extra=("1", "4100"))
        for invalid in ("0", "65537", "12x"):
            check(2, "budget must be 1..65536", extra=("1", invalid))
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
