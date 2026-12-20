"""Small synthetic maps only. No disk required."""
from hashlib import sha256
import struct
import unittest
from unittest.mock import patch
import cow_occupancy as c


def header(count=32, limit=c.MIB):
    size = c.align(c.MAP_HEADER + count * 4)
    offset = c.align(c.HEADER + 2 * size)
    slots = (limit - offset) // c.CHUNK
    h = bytearray(c.HEADER)
    h[:8] = b"SKRCOW01"
    struct.pack_into("<4I6Q", h, 8, 1, c.HEADER, c.CHUNK, 0,
                     count * c.CHUNK, count, limit, slots, size, offset)
    h[160:] = sha256(h[:160]).digest()
    return bytes(h)


H = header()
PIN = sha256(H).hexdigest()
M = c.layout(H, PIN)


def seal(x):
    x = bytearray(x)
    x[32:64] = bytes(32)
    x[32:64] = sha256(x).digest()
    return bytes(x)


def record(generation, values, used=None):
    if used is None:
        used = sum(1 for v in values if v)
    buf = bytearray(M.map_bytes)
    buf[:8] = b"SKRMAP01"
    struct.pack_into("<3Q", buf, 8, generation, used, M.count)
    struct.pack_into("<" + "I" * len(values), buf, 64, *values)
    return seal(buf)


def pack(a, b=None, short=False):
    if b is None:
        b = bytes(M.map_bytes)
    if short:
        return H + a[:64] + b[:64]
    return (H + a + b).ljust(M.prefix_bytes, b"\0")


class Occupancy(unittest.TestCase):
    def test_initial_generation(self):
        z = c.inspect(pack(record(1, [])), PIN)
        self.assertEqual((z["saved_slots"],z["selected_generation"],z["valid_copies"]), (0,1,1))

    def test_newest_and_order(self):
        a,b = record(2,[1]),record(3,[1,0,2])
        for x,y in ((a,b),(b,a)):
            z = c.inspect(pack(x,y), PIN)
            self.assertEqual((z["selected_generation"],z["saved_slots"],z["valid_copies"]),(3,2,2))
            self.assertEqual(z["lower_bound_if_continuous_writer"],2)
            self.assertEqual(z["saved_slot_bytes"],2*c.CHUNK)

    def test_one_generation_many_allocations(self):
        z = c.inspect(pack(record(1,[]),record(2,range(1,M.slots+1))),PIN)
        self.assertEqual(z["saved_slot_pct"],100.0)
        self.assertEqual(z["lower_bound_if_continuous_writer"],M.slots)

    def test_header_does_not_prove_used(self):
        a,b = record(2,[1]),record(3,[1,2])
        bad = b[:64]+bytes(M.map_bytes-64)
        self.assertEqual(pack(a,b,True),pack(a,bad,True))
        self.assertEqual(c.inspect(pack(a,b),PIN)["saved_slots"],2)
        self.assertEqual(c.inspect(pack(a,bad),PIN)["saved_slots"],1)
        small = c.inspect(pack(a,b,True),PIN)
        self.assertEqual(small["reported_slots"],2)
        self.assertIsNone(small["saved_slots"])
        self.assertIsNone(small["lower_bound_if_continuous_writer"])

    def test_reject_both_invalid(self):
        for r in (record(0,[]),record(2,[2]),record(2,[1,1]),
                  record(2,[1,2],3),record(2,[],M.slots+1)):
            with self.assertRaises(ValueError):
                c.inspect(pack(r), PIN)

    def test_padding_and_count(self):
        for offset in (24,64+M.count*4):
            r=bytearray(record(1,[]))
            r[offset] ^= 1
            with self.assertRaises(ValueError):
                c.inspect(pack(seal(r)), PIN)
        with self.assertRaises(ValueError):
            c.inspect(pack(record(1,[]))[:-1]+b"x",PIN)

    def test_same_generation_conflict(self):
        a,b=record(2,[1]),record(2,[0,1])
        self.assertEqual(c.inspect(pack(a,a),PIN)["saved_slots"],1)
        with self.assertRaises(ValueError):
            c.inspect(pack(a,b),PIN)
        self.assertIsNone(c.inspect(pack(a,b,True),PIN)["reported_slots"])

    def test_impossible_history(self):
        for a,b in ((record(3,[1,2]),record(4,[1])),
                    (record(2,[1]),record(3,[2,1])),
                    (record(2,[1]),record(4,[1,2,3])),
                    (record(1,[1]),None),(record(99,[1]),None)):
            result = c.inspect(pack(a,b),PIN)
            self.assertIsNone(result["lower_bound_if_continuous_writer"])

    def test_geometry_and_identity(self):
        with self.assertRaises(ValueError):
            c.inspect(pack(record(1,[])))
        for pos in (0,8,12,16,20,24,32,40,48,56,64,136):
            h = bytearray(H)
            h[pos] ^= 1
            h[160:] = sha256(h[:160]).digest()
            with self.assertRaises(ValueError):
                c.layout(bytes(h),sha256(h).hexdigest())
        h = H[:-1] + bytes([H[-1]^1])
        with self.assertRaises(ValueError):
            c.layout(h,sha256(h).hexdigest())

    def test_reject_guest_payload_or_truncation(self):
        x=pack(record(1,[]))
        for b in (x[:-1],x+b"\0",x[:c.SMALL-1],x[:c.SMALL+1]):
            with self.assertRaises(ValueError):
                c.inspect(b,PIN)

    def test_io_limit_and_change(self):
        # Model only metadata. A request at or beyond the data boundary fails immediately.
        h=header(49152,128*c.MIB)
        g=c.layout(h,sha256(h).hexdigest())
        r=bytearray(g.map_bytes)
        r[:8]=b"SKRMAP01"
        struct.pack_into("<3Q",r,8,1,0,g.count)
        x=(h+seal(r)).ljust(g.prefix_bytes,b"\0")
        self.assertEqual((g.slots,g.map_bytes,g.prefix_bytes),(2041,200704,405504))
        st=c.os.stat_result((0o100600,1,1,1,0,0,g.total_bytes,0,0,0))
        def fake(fd,n,offset):
            self.assertLessEqual(offset+n,g.prefix_bytes)
            return x[offset:offset+n]
        with patch.object(c.os,"open",return_value=9), patch.object(c.os,"close"), \
             patch.object(c.os,"lstat",return_value=st), patch.object(c.os,"fstat",return_value=st), \
             patch.object(c.os,"pread",side_effect=fake) as read, \
             patch.object(c,"layout",return_value=g):
            self.assertEqual(c.read_local("new-stock.cow","empty_fixture")["prefix"]["saved_slots"],0)
            read.side_effect = [h, x[192:256],bytes(64), x, x[:-1]+b"x"]
            with self.assertRaises(ValueError):
                c.read_local("new-stock.cow","empty_fixture")

if __name__ == "__main__":
    unittest.main()
