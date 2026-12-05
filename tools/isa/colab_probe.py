#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Experimental CPU scanner acceleration with a reproducible reference pilot."""
import argparse
import json
import random
import time
from pathlib import Path
from tools.isa import factory_scan as scan
import pypcode

class ReusedContext:
    def __init__(self, original, *args, **kwargs):
        self._ctx=original(*args, **kwargs)
    def reset(self):
        pass
    def __getattr__(self, name):
        return getattr(self._ctx,name)

def run(output, pilot_size):
    probes=list(scan.probes())
    assert len(probes)==106496
    pilot=random.Random(241).sample(probes,pilot_size)
    original_probes=scan.probes
    original_context=pypcode.Context
    try:
        scan.probes=lambda:iter(pilot)
        started=time.monotonic()
        reference=scan.scan()
        slow=time.monotonic()-started
        print(f"Reference pilot: {pilot_size} probes, {slow:.3f}s",flush=True)
        pypcode.Context=lambda *a,**k:ReusedContext(original_context,*a,**k)
        started=time.monotonic()
        accelerated=scan.scan()
        fast=time.monotonic()-started
        print(f"Reuse pilot: {pilot_size} probes, {fast:.3f}s",flush=True)
        if reference!=accelerated:
            raise RuntimeError("pilot differs; context reuse not accepted")
        print("Pilot exact equality PASS; full reuse scan remains experimental",flush=True)
        def progress():
            for i,probe in enumerate(probes,1):
                if i%4096==0:
                    print(f"Experimental full probe {i}/{len(probes)}",flush=True)
                yield probe
        scan.probes=progress
        started=time.monotonic()
        report=scan.scan()
        elapsed=time.monotonic()-started
        report["experimental_context_reuse"]={"pilot_probes":pilot_size,
            "reference_seconds":slow,"reuse_seconds":fast,"full_seconds":elapsed,
            "full_reference_equivalence_verified":False}
        output.parent.mkdir(parents=True,exist_ok=True)
        output.write_text(json.dumps(report,sort_keys=True,indent=2)+"\n",encoding="utf-8")
        print("Factory probe:",json.dumps({k:v for k,v in report.items()
              if k not in ("records","first_lowering_blockers","pcode_primitive_occurrences")},sort_keys=True),flush=True)
        print("Top blockers:",json.dumps(dict(sorted(report["first_lowering_blockers"].items(),
                key=lambda item:(-item[1],item[0]))[:15])),flush=True)
        print("Saved:",output,flush=True)
    finally:
        pypcode.Context=original_context
        scan.probes=original_probes

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--pilot",type=int,default=256)
    args=parser.parse_args()
    if not 128<=args.pilot<=4096: parser.error("pilot outside 128..4096")
    run(args.output,args.pilot)

if __name__=="__main__": main()
