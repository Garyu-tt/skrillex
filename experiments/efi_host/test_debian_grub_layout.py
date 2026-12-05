"""Offline structural regression; synthetic bytes, no signature or boot claim."""
import struct
import unittest

from debian_grub_preflight import check_layout


class LayoutTest(unittest.TestCase):
    def test_pinned_layout_fields(self):
        # Independent literal fixture for the pinned release layout, not an EFI program.
        image = bytearray(0x28F5C0)
        image[:2] = b"MZ"
        struct.pack_into("<I", image, 60, 128)
        image[128:132] = b"PE\0\0"
        struct.pack_into("<HH", image, 132, 0x8664, 5)
        struct.pack_into("<H", image, 148, 240)
        opt = 152
        struct.pack_into("<H", image, opt, 0x20B)
        struct.pack_into("<II", image, opt + 56, 0x28F000, 0x1000)
        struct.pack_into("<H", image, opt + 68, 10)
        struct.pack_into("<I", image, opt + 108, 16)
        struct.pack_into("<II", image, opt + 144, 0x28F000, 0x5C0)
        sections = ((b".text", 0x1000, 0xE000), (b".data", 0xE000, 0x1E000),
                    (b"mods", 0x1E000, 0x28D000), (b".sbat", 0x28D000, 0x28E000),
                    (b".reloc", 0x28E000, 0x28F000))
        for i, (name, start, end) in enumerate(sections):
            struct.pack_into("<8sIIII", image, opt + 240 + 40*i,
                             name, end-start, start, end-start, start)
        struct.pack_into("<IHH", image, 0x28F000, 0x5C0, 0x200, 2)
        original = bytes(image)
        check_layout(original)
        for malformed in (original[:-1], original + b"\0"):
            with self.assertRaisesRegex(ValueError, "file size"):
                check_layout(malformed)
        fields = [(0, "DOS signature"), (60, "PE header"), (128, "PE header")]
        fields += [(offset, "AMD64 EFI application layout") for offset in
                   (132, 134, 148, opt, opt+56, opt+60, opt+68, opt+108)]
        for i, (name, _, _) in enumerate(sections):
            fields += [(opt+240+40*i+delta, "section range for " + name.decode())
                       for delta in (0, 8, 12, 16, 20)]
        fields += [(opt+144, "certificate table"), (opt+148, "certificate table")]
        fields += [(0x28F000+delta, "WIN_CERTIFICATE") for delta in (0, 4, 6)]
        for offset, diagnostic in fields:
            with self.subTest(offset=hex(offset)):
                mutated = bytearray(original)
                mutated[offset] ^= 1
                with self.assertRaisesRegex(ValueError, diagnostic):
                    check_layout(mutated)
        check_layout(original)


if __name__ == "__main__":
    unittest.main()
