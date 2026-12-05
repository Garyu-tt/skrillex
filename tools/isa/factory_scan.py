#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bounded deterministic encoding probe, never executes unknown guest bytes.

Results are byte samples, NOT XED forms, supported instructions or CPUID proof.
Every decoded byte string is classified once. Unexpected compiler bugs fail CI.
"""
from __future__ import annotations
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import pypcode
from tools.isa.sleigh_usir import compile_ops, Unsupported

PREFIXES=(b"",b"\x66",b"\x41",b"\x48",b"\x49",b"\xf2",b"\xf3",b"\x66\x48")
MAPS=(b"",b"\x0f",b"\x0f\x38",b"\x0f\x3a")
# All eight ModRM register groups plus representative memory forms.
MODRM=tuple(0xc0+(group<<3) for group in range(8))+(0x00,0x04,0x05,0x40,0x80)
PC=0x1000

def probes():
    for prefix in PREFIXES:
        for opcode_map in MAPS:
            for opcode in range(256):
                for modrm in MODRM:
                    # Fixed zero tail supplies displacement/immediate bytes.
                    # This is not exhaustive (SIB, VEX/EVEX, mode, prefixes,
                    # nonzero immediates and feature constraints need more).
                    raw=prefix+opcode_map+bytes((opcode,modrm))
                    yield prefix.hex(),opcode_map.hex(),(raw+bytes(15))[:15]

def canonical(value):
    return json.dumps(value,sort_keys=True,separators=(",",":"),ensure_ascii=True)

def scan():
    ctx=pypcode.Context("x86:LE:64:default")
    errors=(pypcode.BadDataError,pypcode.DecoderError,pypcode.UnimplError)
    unique={}
    counts=Counter()
    blockers=Counter()
    operations=Counter()
    samples=0
    for prefix,opcode_map,buf in probes():
        samples+=1
        ctx.reset()
        try:
            decoded=ctx.disassemble(buf,base_address=PC,max_instructions=1).instructions
        except errors:
            counts["decode_rejected_probes"]+=1
            continue
        if len(decoded)!=1 or not 1<=decoded[0].length<=len(buf):
            counts["decode_rejected_probes"]+=1
            continue
        ins=decoded[0]
        code=buf[:ins.length]
        key=code.hex()
        counts["decoded_probes"]+=1
        if key in unique:
            unique[key]["probe_count"]+=1
            continue
        row={"bytes":key,"length":len(code),"mnemonic":ins.mnem,
             "operands":ins.body,"probe_count":1,"first_prefix":prefix,"first_map":opcode_map}
        unique[key]=row
        ctx.reset()
        try:
            ops=ctx.translate(code,base_address=PC,max_instructions=1).ops
        except errors as exc:
            row.update(state="source_translation_blocked",reason=type(exc).__name__)
            continue
        marks=[op for op in ops if op.opcode.name=="IMARK"]
        if not ops or ops[0].opcode.name!="IMARK" or len(marks)!=1 or len(marks[0].inputs)!=1:
            row.update(state="source_translation_blocked",reason="instruction boundary")
            continue
        mark=marks[0].inputs[0]
        if mark.offset!=PC or mark.size!=len(code):
            row.update(state="source_translation_blocked",reason="decoder disagreement")
            continue
        primitive_counts=Counter(op.opcode.name for op in ops[1:])
        row["pcode_primitives"]=dict(sorted(primitive_counts.items()))
        operations.update(primitive_counts)
        try:
            graph=compile_ops(code,PC,ins.mnem,ops[1:],explore_flags=True,
                              explore_memory=True,explore_control=True)
        except Unsupported as exc:
            reason=str(exc)
            row.update(state="lowering_blocked",reason=reason)
            blockers[reason]+=1
        else:
            row.update(state="candidate",usir_nodes=len(graph["nodes"]),
                       graph_sha256=hashlib.sha256(canonical(graph).encode()).hexdigest())
            if "flag_reads" in graph:
                row["requires_flag_contract"]=True
                row["flag_reads"]=graph["flag_reads"]
                row["flag_writes"]=graph["flag_writes"]
            if "memory_reads" in graph or "memory_store_bits" in graph:
                row["requires_memory_contract"]=True
                row["memory_reads"]=graph.get("memory_reads",[])
                if "memory_store_bits" in graph:
                    row["memory_store_bits"]=graph["memory_store_bits"]
            if "control_contract" in graph:
                row["requires_control_contract"]=True
    rows=[unique[k] for k in sorted(unique)]
    states=Counter(row["state"] for row in rows)
    assert sum(states.values())==len(rows)
    assert counts["decoded_probes"]+counts["decode_rejected_probes"]==samples
    assert sum(row["probe_count"] for row in rows)==counts["decoded_probes"]
    assert states["candidate"]>0 and states["lowering_blocked"]>0
    return {"schema_version":1,"kind":"bounded_x86_64_byte_probe","pc":PC,
            "probe_count":samples,"decoded_probes":counts["decoded_probes"],
            "decode_rejected_probes":counts["decode_rejected_probes"],
            "distinct_decoded_bytes":len(rows),"states":dict(sorted(states.items())),
            "mnemonics":len({r["mnemonic"] for r in rows}),
            "candidate_mnemonics":len({r["mnemonic"] for r in rows if r["state"]=="candidate"}),
            "flag_contract_pending":sum(bool(r.get("requires_flag_contract")) for r in rows),
            "memory_contract_pending":sum(bool(r.get("requires_memory_contract")) for r in rows),
            "control_contract_pending":sum(bool(r.get("requires_control_contract")) for r in rows),
            "first_lowering_blockers":dict(blockers.most_common()),
            "pcode_primitive_occurrences":dict(operations.most_common()),
            "records":rows,
            "limitations":["zero-tail legacy-map sample only","no XED identity matching",
                           "candidate does not imply architectural correctness or executable backend support"]}

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--output",required=True,type=Path)
    args=ap.parse_args()
    report=scan()
    args.output.parent.mkdir(parents=True,exist_ok=True)
    args.output.write_text(json.dumps(report,sort_keys=True,indent=2)+"\n",encoding="utf-8")
    print("Factory probe:",canonical({k:v for k,v in report.items() if k not in
           ("records","first_lowering_blockers","pcode_primitive_occurrences")}))
    print("Top blockers:",canonical(dict(Counter(report["first_lowering_blockers"]).most_common(12))))

if __name__=="__main__": main()
