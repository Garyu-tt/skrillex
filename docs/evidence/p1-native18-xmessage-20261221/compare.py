# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the stable fields of two isolated client checks."""
import json
from pathlib import Path
import sys

def compare(ref, new):
    # ASLR and runtime startup change translated entry paths and counts.
    variable = {"blocks", "translated_instruction_positions", "entries", "labeled_vdso_entries"}
    if set(ref) != set(new) or not variable.issubset(ref):
        raise ValueError("metric names")
    for k in variable:
        if type(new[k]) is not int or new[k] < 0:
            raise ValueError(k)
    if not (new["entries"] >= new["blocks"] >= new["xaw_verified_blocks"] > 0
            and new["entries"] >= new["labeled_vdso_entries"]
            and new["translated_instruction_positions"] >= new["blocks"]):
        raise ValueError("impossible counts")
    for k in ref.keys()-variable:
        if json.dumps(ref[k],sort_keys=True) != json.dumps(new[k],sort_keys=True):
            raise ValueError(k)

if __name__ == "__main__":
    a,b=(json.loads(Path(p).read_bytes()) for p in sys.argv[1:])
    compare(a,b)
    print("Matched the pinned client, mapped geometry and pre/post decode checks.")
    print("TBs, entries, xaw TBs, lifted positions", b["blocks"], b["entries"],
          b["xaw_verified_blocks"], b["translated_instruction_positions"])
