"""Small offline mutations for the private G10 sampling audit."""
import struct
import unittest

import measure as m


def triple(i):
    n = 10000*i
    p = f'retired={n} calls={i} rip={m.RIP:x}'
    return (f'native syncs={n} last_size=128\nprogress {p}\n'
            f'runtime-stats final=0 mode=native elapsed-ns={n} clock-valid=1 {p} results={i} '
            f'native-blocks={n} cache-hits=0 counter-overflow=0 status=12 accounting-fault=0\n'
            f'fixed-cache-stats version=2 final=0 retired={n} calls={i} lookups={n} hit_full=0 '
            f'hit_prefix=0 misses={n} miss_pc={i} emit_success={n} emitter_calls={n} '
            'overflow_retries=0 prefix_probes=0 overflow=0\n').encode()


LOG = triple(1)+triple(2)+m.CUT+b'\n'+triple(3)+triple(4)


class Measure(unittest.TestCase):
    def test_intervals(self):
        before,after,sizes = m.parse(LOG+b'progress ret')
        self.assertEqual(len(before),2)
        out = m.describe(after,sizes)
        self.assertEqual(out['delta']['emit_success'],10000)
        self.assertEqual(out['max_consecutive_halted'],2)
        self.assertEqual(out['sample_size_count'],1)
        self.assertEqual(out['sample_mean_bytes_milli'],128000)
        self.assertEqual(m.max_span([{'status':x} for x in [6,12,12,6,12]]),2)

    def test_counter_and_status_rejections(self):
        for old,new in ((b'accounting-fault=0',b'accounting-fault=1'),
                        (b'calls=1',b'calls=2'),(b'syncs=10000',b'syncs=30000'),
                        (b'status=12',b'status=5'),(b'hit_full=0',b'hit_full=1'),
                        (b'prefix_probes=0',b'prefix_probes=0 hit_full=0'),
                        (b'overflow=0',b'overflow=1'),(b'emit_success=10000',b'emit_success=9999')):
            with self.subTest(old=old), self.assertRaises(ValueError):
                m.parse(LOG.replace(old,new,1))

    def test_boundary_and_trailer(self):
        for raw in (LOG+ m.CUT +b'\n', LOG[:-16], LOG+b'native-presenter capture=requested\n',
                    LOG+b'native-presenter frame=1660\n', LOG.replace(m.CUT,b'clear'),
                    LOG+triple(3), LOG+b'stop=3\n', LOG+b'progress malformed\n'):
            with self.assertRaises(ValueError):
                m.parse(raw)

    def test_static_location(self):
        elf=bytearray(168)
        elf[:6]=b'\x7fELF\x02\x01'
        struct.pack_into('<HH',elf,16,2,62)
        struct.pack_into('<Q',elf,32,64)
        struct.pack_into('<HH',elf,54,56,1)
        struct.pack_into('<IIQQQQ',elf,64,1,5,120,m.RIP-11,0,48)
        elf[129:132]=b'\xfb\xf4\xe9'
        syms=b'ffffffff8226e530 t pv_native_safe_halt\nffffffff8226e540 t next\n'
        self.assertEqual(m.locate(syms,elf)['offset'],11)
        for i in [0,18,68,130]:
            bad=elf.copy()
            bad[i]^=1
            with self.assertRaises(ValueError):
                m.locate(syms,bad)
        with self.assertRaises(ValueError):
            m.locate(syms+syms,elf)


if __name__ == '__main__':
    unittest.main()
