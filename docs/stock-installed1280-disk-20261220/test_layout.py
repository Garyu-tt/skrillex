import json
import unittest

import layout as m


class SlotModel:
    """Whole-callback capacity rule only. No simulated data or host filesystem."""
    def __init__(self):
        self.dirty = set()
        self.slots = m.geometry()['slots']
        self.written = 0

    def callback(self, offset, length):
        if offset < 0 or length <= 0 or offset + length > m.ROOT:
            return 0
        touched = set(range(offset // m.CHUNK, (offset+length-1)//m.CHUNK+1))
        if len(self.dirty | touched) > self.slots:
            return 0
        self.dirty.update(touched)
        self.written += length
        return length


class StockLayout(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = m.report()
        cls.g = cls.out['cow']

    def test_published_numbers(self):
        self.assertEqual(self.out, json.loads((m.HERE/'layout.json').read_bytes()))
        self.assertEqual(self.out['base']['sectors'], 6291456)
        self.assertEqual(self.out['base']['resident_pages']*8, 1332632)
        self.assertEqual(self.out['base']['index_pages'], 576)
        self.assertEqual(self.out['published_host_check']['inferred_decoder_bytes'], 95992)
        self.assertEqual(self.out['published_host_check']['predicted_3gib_cow_heap'], 3050608)
        self.assertEqual(self.out['published_host_check']['reproduced_8gib_cow_heap'], 7638128)

    def test_metadata_overlap_and_dirty_flush(self):
        # Header then two contiguous snapshots. Page 49 straddles both maps.
        n = self.g['map_wire']
        def physical(first,last):
            return set(range(first//4096,(last-1)//4096+1))
        initial = physical(0,192+n)
        second = physical(192+n,192+2*n)
        self.assertEqual(len(initial), 50)
        self.assertEqual(initial & second, {49})
        self.assertEqual(len(second-initial), 49)
        self.assertEqual((len(initial|second), self.g['metadata_pages']), (99,99))
        self.assertEqual(self.g['prefix_padding'], 3904)
        self.assertEqual(self.g['snapshot_padding'], 4032)
        self.assertEqual(self.g['data_offset']+m.CHUNK*2041,134164480)

    def test_required_mount_blocks(self):
        self.assertEqual(self.g['file_pages'], 32755)
        self.assertEqual(self.g['free_pages_in_empty_mount'],13)
        self.assertEqual(self.g['data_pages'], 32656)
        for used in (0,1,13,14,49):
            self.assertEqual((32768-used)*4096 >= self.g['cow_file_bytes'], used<=13)
        self.assertGreater(self.g['cow_file_bytes']+m.CHUNK, m.CAP)

    def test_uniform_cap_geometry(self):
        for cap in range(1,1025):
            g = m.geometry(m.ROOT,cap*m.MIB)
            self.assertEqual(g['slots'],16*cap-7)
            self.assertEqual(g['free_pages_in_empty_mount'],13)
            self.assertLessEqual(g['cow_file_bytes'],cap*m.MIB)
        for size, limit in ((0,m.CAP), (m.ROOT-1,m.CAP), (8192*m.MIB+512,m.CAP),
                            (8192*m.MIB,m.MIB), (m.ROOT,0), (m.ROOT,m.CAP-1),
                            (m.ROOT,1025*m.MIB)):
            with self.assertRaises(ValueError):
                m.geometry(size,limit)
        self.assertEqual(m.geometry(512,m.MIB)['chunks'],1)
        self.assertEqual(m.geometry(m.CHUNK+512,m.MIB)['chunks'],2)

    def test_sector_fragmentation(self):
        for length in (512,4096,m.CHUNK):
            d = SlotModel()
            for i in range(2041):
                self.assertEqual(d.callback(i*m.CHUNK,length),length)
            self.assertEqual(d.written,2041*length)
            self.assertEqual(d.callback(2041*m.CHUNK,512),0)
            self.assertEqual(d.callback(0,512),512)
            self.assertEqual(len(d.dirty),2041)

    def test_rewrites_and_boundary(self):
        d = SlotModel()
        for _ in range(2049):
            self.assertEqual(d.callback(0,m.CHUNK),m.CHUNK)
        self.assertGreater(d.written,m.CAP)
        self.assertEqual(len(d.dirty),1)
        self.assertEqual(d.callback(m.CHUNK-512,1024),1024)
        self.assertEqual(d.callback(m.ROOT-512,512),512)
        self.assertEqual(d.callback(m.ROOT-512,1024),0)
        self.assertEqual(len(d.dirty),3)

    def test_callback_vs_segmented_request(self):
        d = SlotModel()
        self.assertEqual(d.callback(0,m.CHUNK*2040),m.CHUNK*2040)
        at = m.CHUNK*2041-512
        self.assertEqual(d.callback(at,1024),0)
        self.assertEqual(len(d.dirty),2040)
        self.assertEqual(d.callback(at,512),512)
        self.assertEqual(d.callback(at+512,512),0)
        self.assertEqual(len(d.dirty),2041)

    def test_heap_and_page_spans(self):
        self.assertEqual(self.out['fresh']['arm64_persistent_with_max_decoder'],3478888)
        self.assertEqual(self.out['fresh']['arm64_persistent_except_decoder'],2954600)
        self.assertNotIn('seen',self.out['fresh']['heap_payload'])
        self.assertEqual(self.out['validation_only']['heap_payload']['seen'],2041)
        for phase in ('fresh','validation_only'):
            a = self.out[phase]
            self.assertGreater(a['unused_of_backend_8mib_bytes'],4*m.MIB)
            for n in list(a['heap_payload'].values())+[a['modeled_stack_bytes']]:
                self.assertEqual(m.span(n),max(1+(n+off-1)//4096 for off in range(4096)))

    def test_callback_source_contract(self):
        src = m.sources()
        backend = src['replay_compressed_disk.c']
        callback = backend.split('size_t replay_compressed_disk_write(',1)[1]
        self.assertLess(callback.index('errno = ENOSPC'),callback.index('write_at('))
        self.assertLess(callback.index('d->scratch, sizeof d->scratch) !='),callback.index('++d->used'))
        self.assertIn('if (!d->map_dirty) return 1;',backend)
        self.assertIn('!d->decoder_bytes || d->decoder_bytes > DECODER_MAX',backend)
        self.assertIn('ZSTD_initStaticDCtx(',backend)
        self.assertIn('frame.windowSize > REPLAY_COMPRESSED_CHUNK',backend)
        self.assertIn('device->io.write(device->io.context, offset, segment->readable',src['virtio_block.c'])
        self.assertIn('disk->written_bytes += done',src['replay_disk.c'])
        self.assertIn('writable && !disk_zstd',src['replay.c'])
        self.assertNotIn('packed.dirty_chunks',src['replay.c'])


if __name__ == '__main__':
    unittest.main()
