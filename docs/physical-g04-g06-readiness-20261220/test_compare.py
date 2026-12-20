"""Synthetic negative controls plus invariants for the redacted numerical output."""
import json, unittest
from pathlib import Path
from unittest.mock import patch
import compare as c

def triple(n=1):
    p = f"retired={8_000_000*n} calls={n}"
    r = (f"runtime-stats {p} rip=0 mode=native clock-valid=1 final=0 counter-overflow=0 "
         f"accounting-fault=0 status=6 results={n} elapsed-ns={n} native-blocks=4 cache-hits=2")
    f = (f"fixed-cache-stats {p} version=2 final=0 overflow=0 lookups=4 hit_prefix=1 hit_full=1 "
         "misses=2 miss_empty=1 miss_pc=1 miss_span=0 miss_budget=0 miss_system=0 miss_bytes=0 "
         "emitter_calls=3 emit_success=2 overflow_retries=1 full_fetches=3")
    return f"progress {p} rip=0\n{r}\n{f}\n".encode()

class RedactionAndBounds(unittest.TestCase):
    def test_partial_end_and_cut_start(self):
        a,b = triple(),triple(2)
        self.assertEqual(len(c.rows(a+b[:-1])),1)
        self.assertEqual(c.rows(a[10:]+b,True)[0][2]["retired"],16_000_000)
        with self.assertRaises(ValueError):
            c.rows(a[:-1])
    def test_bad_pair(self):
        for old,new in [(b"rip=0",b"rip=1"),(b"lookups=4",b"lookups=5"),(b"version=2",b"version=1"),
                        (b"clock-valid=1",b"clock-valid=0"),(b"results=1",b"results=2"),
                        (b"calls=1",b"calls=2"),(b"hit_full=1",b"hit_full=0"),(b"overflow=0",b"overflow=1"),
                        (b"emitter_calls=3",b"emitter_calls=2"),(b"miss_pc=1",b"miss_pc=2")]:
            with self.assertRaises(ValueError):
                c.rows(triple().replace(old,new,1))
    def test_gap_and_monotonicity(self):
        for b in (triple(3),triple(2).replace(b"full_fetches=3",b"full_fetches=2"),triple()):
            with self.assertRaises(ValueError):
                c.rows(triple()+b)
    def test_first_complete_only(self):
        with patch.object(c,"EVENTS",{"a":b"A","b":b"B"}):
            self.assertEqual(c.markers(b"A\nA\nB\n"),[2,6])
            for s in (b"A\nB",b"xA\nB\n",b"B\nA\n"):
                with self.assertRaises(ValueError):
                    c.markers(s)
    def test_later_header_upper_bound(self):
        points=[(i,i+10,{},6) for i in range(0,60,10)]
        samples={i:([i*4+j for j in range(4)],10*i+1,5*i,None) for i in (1,2,3)}
        # The third GET ends inside triple 4. Only triple 5 starts beyond that extent.
        self.assertEqual(c.bracket(points,samples,2,10),(1,5))
        with self.assertRaises(ValueError):
            c.bracket(points,samples,2,5)
        with self.assertRaises(ValueError):
            c.bracket(points[:4],samples,2,10)
    def test_hard_cut(self):
        c.utc("2026-12-20T06:21:59.999999Z")
        with self.assertRaises(ValueError):
            c.utc("2026-12-20T06:22:00Z")
    def test_sync_quantization(self):
        def tick(value):
            return f"syncs={value} last_size=96\n".encode()
        with self.assertRaises(ValueError):
            c.rows(tick(20000)+triple())
        with self.assertRaises(ValueError):
            c.rows(tick(10000)+triple()+tick(30000)+triple(2))
        d=c.rows(tick(10000)+triple())[0][2]
        self.assertEqual(c.stats(c.ZERO,d)["sync_bounds"],[10000,19999])
        twice={k:2*v for k,v in d.items()}
        self.assertEqual(c.stats(d,twice)["sync_bounds"],[1,19999])

    def test_scope_and_fresh_prompt(self):
        p=b"@"*24
        fake=(b"P1GPU-END\n"+p+b"echo\n"
              b"G02_GUEST_READINESS_BEGIN nonce=A records=B\n"
              b"G02_XORG_HELP_STATUS status=0\n"
              b"G02_GUEST_READINESS_COMPLETE nonce=A records=B server_started=false "
              b"frame_claimed=false original_root_writable=false\n"+p)
        self.assertEqual(c.validate_end(fake)["fresh_prompt"],len(fake))
        for bad in (fake[:-1],fake.replace(p,b"?"*24,1),fake.replace(b"status=0",b"status=1"),
                    fake.replace(b"nonce=A",b"nonce=X",1),fake.replace(b"false",b"true",1),
                    fake+fake):
            with self.assertRaises(ValueError):
                c.validate_end(bad)

    def test_archived_ranges(self):
        def pair(name,data):
            h={"name":name,"method":"HEAD","status":200,"headers":[["content-length",str(len(data))]]}
            q={**h,"method":"GET","status":206,"requested_range":[0,len(data)-1],
               "headers":h["headers"]+[["Content-Range",f"bytes 0-{len(data)-1}/{len(data)}"]]}
            return [h,q]
        payloads={k:b"abcdefgh" for k in c.LOGS}
        qs=sum((pair(k,v) for k,v in payloads.items()),[])
        for i,q in enumerate(qs):
            q["requested_utc"]=f"2026-12-20T05:30:0{i}Z"
        self.assertEqual(c.requests(qs,payloads,payloads,False)[1:3],(8,8))
        with self.assertRaises(ValueError):
            c.requests(qs,payloads,payloads,True)
        with self.assertRaises(ValueError):
            c.requests(qs,payloads,{k:b"12345678" for k in c.LOGS},False)
        qs[3]["requested_range"]=[0,5]
        with self.assertRaises(ValueError):
            c.requests(qs,payloads,payloads,False)

    def test_observer_bounds(self):
        def t(i):
            return c.utc(f"2026-12-20T06:00:0{i}Z")
        a=[(None,0,s,[t(i),t(i+1)]) for i,s in [(0,2),(2,5),(4,7),(6,9)]]
        self.assertEqual(c.duration(c.wall_bracket(a,3),c.wall_bracket(a,8)),[1,7])
        self.assertEqual(c.duration(c.wall_bracket(a,3),c.wall_bracket(a,5)),[0,3])
        with self.assertRaises(ValueError):
            c.wall_bracket(a,10)

    def test_public_result(self):
        d=json.loads(Path(__file__).with_name("result.json").read_bytes())
        self.assertEqual((d["g04"]["triples"], d["g06"]["triples"]),(435,426))
        for run,rec in d.items():
            self.assertEqual(rec["selected_sha256"],c.RUNS[run][-1])
            self.assertEqual(sum(rec["status_counts"].values()),rec["triples"])
            for name,w in rec["interiors"].items():
                a,b=name.split("_to_")
                i,j=w["rows"]
                if a!="origin":
                    self.assertLessEqual(rec["marker_rows"][a][1],i)
                if b=="complete":
                    self.assertGreaterEqual(rec["last_rows_before"]["complete"],j)
                else:
                    self.assertGreaterEqual(rec["marker_rows"][b][0],j)
                self.assertEqual(w["rows"],d["g04"]["interiors"][name]["rows"])
                self.assertEqual(w["delta"]["retired"],w["to"]-w["from"])
                self.assertEqual(w["ips"],round(w["delta"]["retired"]*1e9/w["delta"]["elapsed-ns"]))
            self.assertEqual(rec["interiors"]["readiness_begin_to_complete"]["rows"],[325,419])
            for w in [*rec["interiors"].values(),*rec["shared_prefixes"].values(),rec["final_row"]]:
                z=w["delta"]
                self.assertEqual(z["misses"]+z["hit_full"]+z["hit_prefix"],z["lookups"])
                self.assertEqual(z["emitter_calls"],z["emit_success"]+z["overflow_retries"])
                self.assertLessEqual(w["sync_bounds"][0],z["emit_success"])
                self.assertGreaterEqual(w["sync_bounds"][1],z["emit_success"])
            # The only nonnumeric payload allowed in this public report is a file-set digest.
            def visit(o):
                if isinstance(o,list):
                    for child in o:
                        visit(child)
                elif isinstance(o,dict):
                    for k,v in o.items():
                        if k=="selected_sha256":
                            self.assertRegex(v,r"^[a-f0-9]{64}$")
                        else:
                            visit(v)
                else:
                    self.assertIsInstance(o,(int,float))
            visit(rec)

if __name__=="__main__":
    unittest.main()
