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
            ("POOL", 0, "key=3"),
            ("MAX_ADDRESS", 0, "EFI return 0x0"),
            ("", 0, "EFI return 0x0"),
            ("WRITE_HEADER", 2, "fault"),
            ("ENTER_HEADER", 2, "outside code"),
            ("ABOVE_HEADER", 2, "fault"),
        ]:
            source = asm.with_name("max_address.S") if symbol == "MAX_ADDRESS" else asm
            if symbol == "POOL":
                source = asm.with_name("pool.S")
            args = ["--defsym", symbol + "=1"] if symbol else []
            subprocess.run(["as", "--64", *args, "-o", obj, source], check=True)
            subprocess.run(["objcopy", "-O", "binary", "-j", ".text", obj, binary], check=True)
            payload = binary.read_bytes()
            fixture = bytearray(image)
            section = pe + 24 + struct.unpack_from("<H", image, pe + 20)[0]
            raw_size, raw = struct.unpack_from("<II", image, section + 16)
            assert len(payload) <= raw_size
            struct.pack_into("<I", fixture, section + 8, len(payload))
            fixture[raw:raw + len(payload)] = payload
            probe.write_bytes(fixture)
            if symbol == "MAX_ADDRESS":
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
        for invalid in ("0", "65537", "12x", "+1", " 1", "1 ", "-1",
                        "-4294967295", "-18446744073709551615",
                        "184467440737095516160", ""):
            check(2, "budget must be 1..65536", extra=("1", invalid))
        # A signed unsigned-width magnitude used to wrap to a valid small
        # allocation/budget. Exercise both common host unsigned long widths.
        for invalid in ("+1", " 1", "1 ", "-4294967295",
                        "-18446744073709551615", "184467440737095516160", ""):
            check(2, "arena must fit", extra=(invalid,))
        for invalid in ("+40", " 40", "40 ", "-4294967256",
                        "-18446744073709551576", "184467440737095516160", ""):
            check(2, "RAM limit must be", kib=invalid)
        # Reject embedded whitespace, non-decimal notation and non-ASCII
        # digits consistently for all three numeric arguments.
        for invalid in ("1 0", "1\t0", "1\n0", "\t1", "1\n", "0x10", "1.0",
                        "1e0", "\uff11", "\u0661", "4294967295",
                        "18446744073709551615"):
            check(2, "budget must be 1..65536", extra=("1", invalid))
            check(2, "arena must fit", extra=(invalid,))
            check(2, "RAM limit must be", kib=invalid)
        check(2, "budget 65536 exhausted after 65536 instructions at 0x11000",
              extra=("1", "00065536"))
        # Leading zeroes are decimal digits, not octal syntax.
        check(2, "budget 1 exhausted after 1 instructions at 0x11000",
              kib="040", extra=("01", "01"))
        # Invalid resource arguments must fail before even attempting to open
        # the fixture. Use an absent path so an early fopen changes the error.
        missing = Path(directory) / "absent-budget-probe.efi"
        for kib, extra, diagnostic in (
            *((value, ("1", "1"), "EFI RAM limit must be")
              for value in ("39", "+40", " 40", "184467440737095516160")),
            *(("40", (value, "1"), "arena must fit")
              for value in ("0", "9", "+1", "184467440737095516160")),
            *(("40", ("1", value), "EFI step budget must be")
              for value in ("0", "65537", "+1", "184467440737095516160")),
        ):
            result = subprocess.run([runner, kib, missing, *extra], capture_output=True, text=True)
            assert result.returncode == 2 and not result.stdout, result
            assert result.stderr.startswith(diagnostic) and str(missing) not in result.stderr, result
        # A valid decimal budget must get as far as the missing-file error.
        result = subprocess.run([runner, "040", missing, "01", "00065536"],
                                capture_output=True, text=True)
        assert result.returncode == 2 and not result.stdout, result
        assert result.stderr.startswith(str(missing) + ":"), result
        assert not missing.exists()
        # The fixed seven pages plus arena must fit even when RAM >= 40 KiB.
        # A zero remaining image budget is valid at the argument gate; file
        # validation is a separate stage. Exercise both inclusive RAM bounds.
        for arena in range(1, 9):
            overhead_kib = (7 + arena) * 4
            maximum_kib = 65536 + overhead_kib
            minimum_kib = max(40, overhead_kib)
            for kib, valid in ((minimum_kib - 1, False), (minimum_kib, True),
                               (maximum_kib, True), (maximum_kib + 1, False)):
                for extra in ((str(arena),), (str(arena), "1")):
                    result = subprocess.run([runner, str(kib), missing, *extra],
                                            capture_output=True, text=True)
                    assert result.returncode == 2 and not result.stdout, result
                    prefix = str(missing) + ":" if valid else f"EFI RAM limit must be {minimum_kib}..{maximum_kib} KiB"
                    assert result.stderr.startswith(prefix), result
        for kib, valid in ((39, False), (40, True), (65568, True), (65569, False)):
            result = subprocess.run([runner, str(kib), missing], capture_output=True, text=True)
            assert result.returncode == 2 and not result.stdout, result
            prefix = str(missing) + ":" if valid else "EFI RAM limit must be 40..65568 KiB"
            assert result.stderr.startswith(prefix), result
        assert not missing.exists()
        # Test the separate image budget after the argument gate with a
        # minimal returning guest (no dependence on the arena allocation map).
        short_guest = bytearray(image)
        short_guest[raw:raw+3] = bytes.fromhex("31 c0 c3")
        required = struct.unpack_from("<I", short_guest, pe + 24 + 56)[0]
        assert required == 8192
        probe.write_bytes(short_guest)
        for arena in range(1, 9):
            overhead_kib = (7 + arena) * 4
            exact_kib = overhead_kib + required // 1024
            for kib in (exact_kib, exact_kib + 1):
                check(0, "EFI return 0x0", kib, (str(arena),))
            if exact_kib - 1 >= max(40, overhead_kib):
                result = subprocess.run([runner, str(exact_kib - 1), probe, str(arena)],
                                        capture_output=True, text=True)
                assert result.returncode == 2 and not result.stdout, result
                assert result.stderr.strip() == "EFI SizeOfImage=8192 exceeds image budget=7168 bytes", result
        # A larger declared image must also be rejected before loader/guest
        # execution at the exact budget of the original image.
        too_large = bytearray(short_guest)
        struct.pack_into("<I", too_large, pe + 24 + 56, 12288)
        probe.write_bytes(too_large)
        for arena in range(1, 9):
            kib = (7 + arena) * 4 + required // 1024
            result = subprocess.run([runner, str(kib), probe, str(arena)],
                                    capture_output=True, text=True)
            assert result.returncode == 2 and not result.stdout, result
            assert result.stderr.strip() == "EFI SizeOfImage=12288 exceeds image budget=8192 bytes", result
        enlarged = bytearray(image)
        struct.pack_into("<I", enlarged, pe + 24 + 56, 12288)
        probe.write_bytes(enlarged)
        check(2, "SizeOfImage=12288 exceeds image budget=8192")
        # Malformed preflight headers must not be diagnosed as image budget
        # failures, even when the underlying SizeOfImage exceeds the budget.
        cases = []
        for offset, fmt, value in (
            (0, "<H", 0), (60, "<I", 63), (60, "<I", len(image)),
            (60, "<I", 0xffffffff), (pe, "<I", 0),
            (pe + 20, "<H", 59), (pe + 20, "<H", 0xffff),
            (pe + 24, "<H", 0x10b),
        ):
            malformed = bytearray(enlarged)
            struct.pack_into(fmt, malformed, offset, value)
            cases.append((malformed, "invalid EFI PE32+ header"))
        cases.extend((enlarged[:length], message) for length, message in (
            (63, "truncated DOS header"),
            (pe + 23, "invalid EFI PE32+ header"),
            (pe + 24 + 59, "invalid EFI PE32+ header"),
        ))
        cases.append((enlarged, "EFI SizeOfImage=12288 exceeds image budget=8192 bytes"))
        for data, message in cases:
            probe.write_bytes(data)
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True)
            assert result.returncode == 2 and not result.stdout, result
            assert result.stderr.strip() == message, result
        probe.write_bytes(image[:pe + 24 + 58])
        check(2, "invalid EFI PE32+ header")
        # File-length preflight is inclusive at the cap; use malformed zero-filled
        # sparse fixtures so no guest or loader execution is required.
        for length, message in (
            (0, "truncated DOS header"),
            (63, "truncated DOS header"),
            (64, "invalid EFI PE32+ header"),
            (64 * 1024 * 1024 - 1, "invalid EFI PE32+ header"),
            (64 * 1024 * 1024, "invalid EFI PE32+ header"),
            (64 * 1024 * 1024 + 1, "EFI file exceeds 67108864 bytes"),
        ):
            with probe.open("wb") as out:
                out.truncate(length)
            result = subprocess.run([runner, "40", probe], capture_output=True, text=True)
            assert result.returncode == 2 and not result.stdout, result
            assert result.stderr.strip() == message, result
        # Preflight must accept the exact 60-byte optional-header boundary,
        # even at an unaligned PE offset, and reject a one-byte truncation
        # before consulting SizeOfImage. Oversized allocation avoids the loader.
        for header_offset in (64, 65, 4095):
            opt_offset = header_offset + 24
            for declared, available in ((59, 60), (60, 59), (60, 60), (60, 61), (61, 60), (61, 61)):
                minimal = bytearray(opt_offset + 61)
                minimal[:2] = b"MZ"
                struct.pack_into("<I", minimal, 60, header_offset)
                minimal[header_offset:header_offset+4] = b"PE\0\0"
                struct.pack_into("<H", minimal, header_offset + 20, declared)
                struct.pack_into("<H", minimal, opt_offset, 0x20b)
                struct.pack_into("<I", minimal, opt_offset + 56, 8193)
                probe.write_bytes(minimal[:opt_offset + available])
                result = subprocess.run([runner, "40", probe], capture_output=True, text=True, timeout=30)
                assert result.returncode == 2 and not result.stdout, result
                expected = ("EFI SizeOfImage=8193 exceeds image budget=8192 bytes"
                            if 60 <= declared <= available else "invalid EFI PE32+ header")
                assert result.stderr.strip() == expected, (header_offset, declared, available, result)


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
