#!/usr/bin/env python3
"""Read only selected, archived local prefixes. Emit aggregate numbers, never guest text."""
from datetime import datetime, timezone
from hashlib import sha256
from pathlib import Path
import argparse
from collections import Counter
import json
import os
import re
import sys

CUT = datetime(2026, 12, 20, 6, 22, tzinfo=timezone.utc)
# Each tuple pins a full snapshot, first sightings in the earlier interval,
# the last completed poll before that snapshot and the digest of selected inputs.
RUNS = {
    "g04": ("proof-20261220T024244.064449Z",
            "167d6805e2be03c3b974dd781c892b278aa486810d5002c33c740141616b395c",
            [22,49,52,53,55,55,65],94,
            ["020224.172087", "020229.522240", "020314.520251", "024121.118281", "024140.352867"],
            "ea0fcd9fb8378d7b0226c6d33cfbd4a88bcceb6f56aef427cba094cd09e45582"),
    "g06": ("proof-20261220T062126.648549Z",
            "9eb4b3668ee46b1a064b7074e7d89132e9176e7f5a7be93f264ee06119b3cf26",
            [21,46,49,51,52,52,62],90,
            ["054243.753383", "062007.013677"],
            "c586ba77468e8ff8ce78fb8767d24e45866bb36c1fa265239e31b1753583ed08"),
}
EVENTS = {
    "initrd_free": rb"\[[ ]*\d+\.\d+\] Freeing initrd memory",
    "init": rb"\[[ ]*\d+\.\d+\] Run /init as init process",
    "drm": rb"\[[ ]*\d+\.\d+\] \[drm\] Initialized virtio_gpu",
    "observed": b"P1GPU-OBSERVED",
    "driver_pass": b"P1GPU-DRIVER-PASS",
    "gpu_end": b"P1GPU-END",
    "readiness_begin": b"G02_GUEST_READINESS_BEGIN",
}
METRICS = ("elapsed-ns retired calls native-blocks cache-hits lookups hit_prefix hit_full misses "
           "miss_empty miss_pc miss_span miss_budget miss_system miss_bytes full_fetches emit_success "
           "emitter_calls overflow_retries sync_tick").split()
ZERO = dict.fromkeys(METRICS, 0)
LOGS = ("runner.log", "serial.log")
def check(value, code):
    if not value:
        raise ValueError(code)

def read(path, limit, digest=None):
    check(not path.is_symlink() and path.is_file(), "file")
    with path.open("rb") as f:
        b = f.read(limit+1)
    check(0 < len(b) <= limit, "size")
    if digest is not None:
        digest.update(sha256(b).digest())
    return b

def utc(v):
    t = datetime.fromisoformat(v.replace("Z","+00:00"))
    check(t.tzinfo == timezone.utc and t < CUT, "cut")
    return t

def markers(data):
    offsets = []
    for pattern in EVENTS.values():
        hits = list(re.finditer(rb"(?m)^"+pattern+rb"[^\n]*\n", data))
        check(hits, "marker")
        offsets.append(hits[0].end())  # Some kernel lines are replayed later.
    check(all(a < b for a,b in zip(offsets, offsets[1:])), "marker order")
    return offsets

def fields(line):
    tokens = [t.split("=", 1) for t in line.decode("ascii").split()[1:]]
    d = dict(tokens)
    check(len(tokens) == len(d), "duplicate")
    return {k:(v if k in ("rip","mode") else int(v)) for k,v in d.items()}

def rows(data, tail=False):
    """Retain byte intervals of complete progress + runtime + fixed v2 triples."""
    lines = data.split(b"\n")[:-1]
    result = []
    pos = tick = 0
    for i,line in enumerate(lines):
        start, pos = pos, pos+len(line)+1
        m = re.search(rb"(?:^| )syncs=(\d+) last_size=\d+$", line)
        if m:
            value = int(m[1])
            check(value==tick+10000 or (tail and not tick), "sync cadence")
            tick = value
        if not line.startswith(b"progress ") or (tail and i==0):
            continue
        if i+2 >= len(lines):
            break
        check(lines[i+1].startswith(b"runtime-stats ") and
              lines[i+2].startswith(b"fixed-cache-stats "), "adjacency")
        p, r, f = map(fields, lines[i:i+3])
        check(p["rip"]==r["rip"] and all(p[k]==r[k]==f[k] for k in ("retired","calls")), "pair")
        check(r["mode"]=="native" and r["clock-valid"]==1 and f["version"]==2
              and r["final"]==f["final"]==f["overflow"]==r["counter-overflow"]==r["accounting-fault"]==0
              and r["results"]==r["calls"], "runtime")
        check(f["lookups"]==f["hit_prefix"]+f["hit_full"]+f["misses"] and
              f["misses"]==sum(f[k] for k in METRICS if k.startswith("miss_")) and
              f["emitter_calls"]==f["emit_success"]+f["overflow_retries"] and
              f["lookups"]>=r["native-blocks"]>=r["cache-hits"], "accounting")
        d = r | f | {"sync_tick":tick}
        d = {k:d[k] for k in METRICS}
        prior = result[-1][2] if result else ZERO
        check(all(prior[k]<=v for k,v in d.items()) and prior["elapsed-ns"] < d["elapsed-ns"], "decrease")
        if result or not tail:
            check(8_000_000 <= d["retired"]-prior["retired"] < 8_010_000, "gap")
        result.append((start,pos+len(lines[i+1])+len(lines[i+2])+2,d,r["status"]))
    check(result, "no triples")
    if not tail:
        check(len(result)==sum(l.startswith(b"fixed-cache-stats ") for l in lines), "orphan")
    return result

def bracket(points, sample, first, end):
    """The log extents are non-atomic. Require a later runner HEAD and a subsequent new triple."""
    before, seen, later = (sample[i] for i in (first-1,first,first+1))
    check(before[2]<end<=seen[2] and before[0][1]<before[0][2]
          and seen[0][3]<later[0][0], "marker bracket")
    lower = [i for i,(_,b,_,_) in enumerate(points) if b<=before[1]]
    upper = [i for i,(a,_,_,_) in enumerate(points) if a>=later[1]]
    check(lower and upper and lower[-1]<upper[0], "runner bracket")
    return lower[-1]+1,upper[0]+1

def stats(start,end):
    d = {k:end[k]-start[k] for k in METRICS}
    check(all(v>=0 for v in d.values()) and all(d[k]>0 for k in ("elapsed-ns","retired","lookups","misses")), "window")
    return {
        "from":start["retired"],"to":end["retired"],"seconds":round(d["elapsed-ns"]/1e9,3),
        "ips":round(1e9*d["retired"]/d["elapsed-ns"]),
        "delta":d,
        "sync_bounds":[max(0,d["sync_tick"]-(9999 if start["retired"] else 0)),d["sync_tick"]+9999],
        "miss_pct":round(d["misses"]*100/d["lookups"],4),
        "pc_pct_of_misses":round(d["miss_pc"]*100/d["misses"],4),
        "emitter_calls_per_ki":round(d["emitter_calls"]*1000/d["retired"],3),
        "lookups_per_ki":round(d["lookups"]*1000/d["retired"],3),
    }

def bounds(a,b):
    # Independent outer bounds. Never estimate an event rate by interpolating across a gap.
    out = {}
    for k in ("elapsed-ns","retired","lookups","misses","miss_pc","emitter_calls","overflow_retries"):
        lo = max(0,b[0][k]-a[1][k])
        hi = b[1][k]-a[0][k]
        check(hi>=lo, "stage order")
        out[k]=[lo,hi]
    return out


def validate_end(data):
    """Check both prompts, the matching challenge and the numeric help exit. Return byte ends."""
    def unique(key):
        hits = list(re.finditer(rb"(?m)^"+key+rb"\b[^\n]*\n", data))
        check(len(hits)==1, "completion marker")
        hit = hits[0]
        pairs = re.findall(rb"\b(\w+)=([^\s]+)",hit[0])
        check(len(pairs)==len(dict(pairs)), "duplicate field")
        return hit.end(), dict(pairs)
    gpu,_ = unique(b"P1GPU-END")
    start,a = unique(b"G02_GUEST_READINESS_BEGIN")
    status,s = unique(b"G02_XORG_HELP_STATUS")
    end,z = unique(b"G02_GUEST_READINESS_COMPLETE")
    check(gpu<start<status<end<len(data) and s[b"status"]==b"0","completion order")
    check(all(a[k] and a[k]==z[k] for k in (b"nonce",b"records")), "challenge")
    check(all(z[k]==b"false" for k in
              (b"server_started",b"frame_claimed",b"original_root_writable")), "scope")
    prompt = data[end:]
    check(len(prompt)==24 and data[gpu:gpu+24]==prompt and
          data.count(prompt)==2 and gpu+24<start, "prompt")
    return {"first_prompt":gpu+24, "input_visible":gpu+25, "readiness_begin":start,
            "help_status":status, "complete":end, "fresh_prompt":len(data)}

def requests(qs, full, payloads, complete):
    # Archived header lengths fix the file boundaries. No network operations.
    names = LOGS[::-1] if complete else LOGS
    qs = [q for q in qs if q["name"] in LOGS]
    check([(q["name"],q["method"]) for q in qs]==[(n,m) for n in names for m in ("HEAD","GET")],"order")
    times = [utc(q["requested_utc"]) for q in qs]
    check(all(x<y for x,y in zip(times,times[1:])),"clock")
    ends = {}
    for h,q in (qs[:2],qs[2:]):
        name = q["name"]
        lo,hi = q["requested_range"]
        n = hi+1
        headers = {k.lower():v for k,v in q["headers"]}
        length = {k.lower():v for k,v in h["headers"]}["content-length"]
        m = re.fullmatch(r"bytes (\d+)-(\d+)/(\d+)",headers["content-range"])
        check(h["status"]==200 and q["status"]==206 and m and int(length)==n
              and (lo,hi)==(int(m[1]),int(m[2])) and int(m[3])>=n and lo>=0, "extent")
        b = payloads[name]
        check(len(b)==n-lo==int(headers["content-length"]), "range")
        check(n<=len(full[name]) and b==full[name][lo:n] and (not complete or lo==0),"prefix")
        ends[name]=n
    return times, ends["runner.log"], ends["serial.log"], times[:2] if complete else times[2:]

def observation(folder, identity, full, digest):
    o = json.loads(read(folder/"observation.json", 256*1024, digest))
    r = o["result"]
    check(o["schema"]=="s34-bounded-http-observation-v1" and r["validated"] is True
          and r["snapshot_atomic"] is False and r["complete_lines_only"] is True
          and r["expected_identity"]==identity, "identity")
    payloads={n:read(folder/n.replace(".log",".tail.bin"),32768,digest) for n in LOGS}
    return requests(o["requests"],full,payloads,False)

def proof(folder, digest, full=None, identity=None, expected_hash=None):
    raw = read(folder/"snapshot.json",262144,digest)
    if expected_hash:
        check(sha256(raw).hexdigest()==expected_hash,"proof digest")
    s = json.loads(raw)
    check(utc(s["observed_utc"])<utc(s["finished_utc"]) and s["snapshot_atomic"] is False,"proof time")
    if identity is not None:
        check(identity==s["identity"],"identity")
    qs = json.loads(read(folder/"requests.json",262144,digest))
    files = {}
    for name,limit in zip(LOGS,(2600000,70000)):
        rec=s["files"][name]
        files[name]=read(folder/name,limit,digest)
        check(len(files[name])==rec["size"] and sha256(files[name]).hexdigest()==rec["sha256"],"log digest")
    return s,files,requests(qs,full or files,files,True)

def wall_bracket(series, offset):
    """HEAD at last absent to GET at first present. Same observer clock only."""
    a = [rec for rec in series if rec[2]<offset]
    b = [rec for rec in series if rec[2]>=offset]
    check(a and b and a[-1][3][0]<b[0][3][1],"observer bracket")
    return a[-1][3][0], b[0][3][1]

def duration(a,b):
    return [max(0,round((b[0]-a[1]).total_seconds(),3)), round((b[1]-a[0]).total_seconds(),3)]

def lower_before(points, sample, end):
    prev = [r for r in sample.values() if r[2]<end]
    # In a minute poll the runner GET precedes the serial HEAD.
    n = max(k+1 for k,row in enumerate(points) if row[1]<=prev[-1][1])
    return n

def load(run,root):
    name,pin,first,last,supplemental,signature = RUNS[run]
    h = sha256()
    meta,full,final = proof(root/name,h,expected_hash=pin)
    check(meta["prompt_suffix"] is True,"prompt flag")
    offsets = markers(full["serial.log"])
    ends = validate_end(full["serial.log"])
    points = rows(full["runner.log"])
    check(points[-1][2]["sync_tick"]>0,"sync")
    series=[final]
    for t in supplemental:
        _,_,req = proof(root/("proof-20261220T"+t+"Z"),h,full,meta["identity"])
        series.append(req)
    names = sorted(n for n in os.listdir(root/"observations")
                   if n<name[6:] and re.fullmatch(r"20261220T\d{6}\.\d{6}Z-[a-f0-9]{8}",n))
    check(len(names)==last, "samples")
    selection = sorted({n+x for n in first for x in (-1,0,1)} | {first[4]+2,80} | set(range(last-3,last+1)))
    samples = {}
    for n in selection:
        samples[n]=observation(root/"observations"/names[n-1],meta["identity"],full,h)
    series = sorted(series + list(samples.values()))
    for a,b in zip(series,series[1:]):
        check(a[0][-1]<b[0][0] and a[1]<=b[1] and a[2]<=b[2],"series")
    check(h.hexdigest()==signature,"samples digest")
    table = [ZERO]+[r[2] for r in points]
    events = {}
    for key,n,end in zip(EVENTS,first,offsets):
        events[key] = bracket(points,samples,n,end)
    times = {key:wall_bracket(series,end) for key,end in ends.items()}
    legs = [("first_prompt","input_visible"),("first_prompt","readiness_begin"),
            ("readiness_begin","help_status"),("readiness_begin","complete"),
            ("readiness_begin","fresh_prompt"),("complete","fresh_prompt")]
    begin = tuple(table[i] for i in events["readiness_begin"])
    prefix = {k:lower_before(points,samples,ends[k]) for k in ("help_status","complete","fresh_prompt")}
    info = {
        "selected_sha256":h.hexdigest(), "triples":len(points),
        "status_counts":dict(Counter(p[3] for p in points)), "sample_indices":selection,
        "marker_rows":events, "last_rows_before":prefix,
        "observer_seconds":{a+"_to_"+b:duration(times[a],times[b]) for a,b in legs},
        "event_bounds":{k:bounds((ZERO,ZERO),tuple(table[i] for i in pair)) for k,pair in events.items()},
        "readiness_begin_to_last_row":bounds(begin,(table[-1],table[-1])),
        "final_row":stats(ZERO,table[-1]),
    }
    return table,info

def compare(g04,g06):
    tables, out = {}, {}
    for run,root in (("g04",g04),("g06",g06)):
        tables[run], out[run] = load(run,root)
    for a,b in (("origin","initrd_free"),("initrd_free","init"),("init","gpu_end"),
                ("gpu_end","readiness_begin"),("readiness_begin","complete")):
        i = 0 if a=="origin" else max(rec["marker_rows"][a][1] for rec in out.values())
        j = min(rec["last_rows_before"][b] if b=="complete" else rec["marker_rows"][b][0]
                for rec in out.values())
        check(j>i,"common interval")
        for run,rec in out.items():
            w = stats(tables[run][i],tables[run][j])
            rec.setdefault("interiors",{})[a+"_to_"+b] = {"rows":[i,j],**w}
    for run,rec in out.items():
        rec["shared_prefixes"] = {str(n):stats(ZERO,tables[run][n])
                                  for n in (330,min(r["triples"] for r in out.values()))}
    return out

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--g04",type=Path,required=True,help="local G04 archive directory")
    parser.add_argument("--g06",type=Path,required=True,help="local G06 archive directory")
    args=parser.parse_args()
    try:
        print(json.dumps(compare(args.g04,args.g06),sort_keys=True,indent=2))
    except Exception as exc:
        # Never pass parser messages or private input fragments through to the report.
        t=exc.__traceback__
        while t.tb_next:
            t=t.tb_next
        print("Rejected",type(exc).__name__,"line",t.tb_lineno,file=sys.stderr)
        sys.exit(1)
