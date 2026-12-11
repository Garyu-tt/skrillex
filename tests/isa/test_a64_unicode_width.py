# SPDX-License-Identifier: GPL-3.0-or-later
import tracemalloc
import unittest

from check_a64_alu_catalog import require_unicode_scalars


class UnicodeWidthTests(unittest.TestCase):
    def test_wide_flat_containers(self):
        for value in (['ok'] * 65536, {str(i): 'ok' for i in range(65536)}):
            with self.subTest(container=type(value).__name__):
                if tracemalloc.is_tracing():
                    require_unicode_scalars(value)
                else:
                    tracemalloc.start()
                    try:
                        require_unicode_scalars(value)
                        peak = tracemalloc.get_traced_memory()[1]
                    finally:
                        tracemalloc.stop()
                    self.assertLess(peak, 256 * 1024)

    def test_surrogates_at_both_ends_of_wide_containers(self):
        for bad in ('\ud800', '\udfff'):
            for first in (False, True):
                good_list = ['ok'] * 4096
                good_dict = {str(i): 'ok' for i in range(4096)}
                for value in (
                    [bad] + good_list if first else good_list + [bad],
                    {bad: 'ok', **good_dict} if first else {**good_dict, bad: 'ok'},
                    {'bad': bad, **good_dict} if first else {**good_dict, 'bad': bad},
                ):
                    with self.subTest(bad=repr(bad), first=first, container=type(value).__name__):
                        with self.assertRaisesRegex(ValueError, 'invalid catalog Unicode string'):
                            require_unicode_scalars(value)
                        require_unicode_scalars(good_dict)


if __name__ == '__main__':
    unittest.main()
