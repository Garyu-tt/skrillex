#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Inventory pinned AARCHMRS A64 nodes, retaining inherited constraints.
Inventory is not a decoder or an assertion of Cortex-A57 availability.
"""
import argparse
import hashlib
import json
import re
from pathlib import Path
import subprocess

def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()

def ruled_out(condition, excluded):
    """Prove a predicate false using only explicit profile exclusions."""
    if not isinstance(condition, dict):
        raise ValueError("invalid AARCHMRS predicate object")
    kind = condition.get("_type")
    if kind == "AST.Bool":
        return condition.get("value") is False
    if kind == "AST.Function" and condition.get("name") == "IsFeatureImplemented":
        args = condition.get("arguments", [])
        if not isinstance(args, list) or any(not isinstance(arg, dict) for arg in args):
            raise ValueError("invalid AARCHMRS predicate arguments")
        if len(args) != 1 or args[0].get("_type") != "AST.Identifier":
            return False
        name = args[0].get("value")
        if not isinstance(name, str):
            raise ValueError("invalid AARCHMRS predicate identifier")
        return name in excluded
    if kind == "AST.BinaryOp":
        op = condition.get("op")
        if not isinstance(op, str):
            raise ValueError("invalid AARCHMRS predicate operator")
        if op not in ("&&", "||"):
            return False
        left = ruled_out(condition.get("left"), excluded)
        right = ruled_out(condition.get("right"), excluded)
        return (left or right) if op == "&&" else (left and right)
    return False


def inventory(document, profile):
    if document.get("_type") != "Instruction.Instructions":
        raise ValueError("unexpected AARCHMRS schema")
    roots = [node for node in document["instructions"] if node.get("name") == "A64"]
    if len(roots) != 1 or roots[0].get("read_width") != 32:
        raise ValueError("expected exactly one 32-bit A64 root")
    rows, seen = [], set()
    excluded = {"FEAT_" + name for name in profile.get("capability_policy", {}).get("excluded", [])}
    allowed = {"Instruction.InstructionSet", "Instruction.InstructionGroup",
               "Instruction.Instruction", "Instruction.InstructionAlias",
               "Instruction.InstructionInstance"}
    def walk(node, path, constraints, encodings, operation):
        kind = node["_type"]
        if kind not in allowed:
            raise ValueError("unknown instruction node: " + kind)
        name = node["name"]
        path = path + [name]
        if node.get("condition") is not None:
            constraints = constraints + [node["condition"]]
        if node.get("encoding") is not None:
            encodings = encodings + [node["encoding"]]
        operation = node.get("operation_id") or operation
        if kind in {"Instruction.Instruction", "Instruction.InstructionAlias",
                    "Instruction.InstructionInstance"}:
            identity = {"path":path,"kind":kind,"encodings":encodings,
                        "conditions":constraints,"operation":operation}
            uid = "a64:" + hashlib.sha256(canonical(identity)).hexdigest()[:24]
            if uid in seen:
                raise ValueError("duplicate A64 identity " + uid)
            seen.add(uid)
            rows.append({"id":uid, **identity,
                         "assembly":node.get("assembly"),
                         "assertions":node.get("assertions"),
                         "metadata":{k:v for k,v in node.items() if k not in
                            {"children","encoding","condition","assembly","assertions"}},
                         "target_state":("excluded" if any([ruled_out(c, excluded) for c in constraints])
                                         else "unclassified")})
        for child in node.get("children", []):
            walk(child,path,constraints,encodings,operation)
    walk(roots[0],[],[],[],None)
    if not rows:
        raise ValueError("empty A64 inventory")
    rows.sort(key=lambda x:x["id"])
    return {"schema_version":1,"architecture":"A64","profile":profile,
            "source_sha256":hashlib.sha256(canonical(document)).hexdigest(),
            "entry_count":len(rows),"forms":rows}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root",type=Path,required=True)
    parser.add_argument("--profile",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    args=parser.parse_args()
    profile=json.loads(args.profile.read_text())
    revision=subprocess.check_output(["git","-C",str(args.source_root),"rev-parse","HEAD"],text=True).strip()
    if revision != profile["source"]["revision"]:
        raise ValueError("AARCHMRS revision mismatch")
    if subprocess.check_output(["git","-C",str(args.source_root),"status","--porcelain"],text=True).strip():
        raise ValueError("AARCHMRS checkout is not clean")
    document=json.loads((args.source_root/"Instructions.json").read_text())
    result=inventory(document,profile)
    args.output.parent.mkdir(parents=True,exist_ok=True)
    args.output.write_bytes(canonical(result)+b"\n")
    print("A64 inventory:",result["entry_count"],"instruction/alias/instance records;",
          sum(row["target_state"] == "excluded" for row in result["forms"]), "excluded by profile")
if __name__=="__main__":
    main()def fixed_bits(encodings):
    """Return necessary fixed opcode bits. Feature and operand predicates still apply."""
    mask = value = 0
    for encoding in encodings:
        if (not isinstance(encoding, dict) or not isinstance(encoding.get("values"), list)
                or any(not isinstance(field, dict) for field in encoding["values"])):
            raise ValueError("invalid A64 encoding container")
        for field in encoding["values"]:
            start, width = field["range"]["start"], field["range"]["width"]
            pattern = field["value"]["value"]
            advisory = field["should_be_mask"]["value"]
            if not (type(start) is int and type(width) is int
                    and isinstance(pattern, str) and isinstance(advisory, str)
                    and 0 <= start < start + width <= 32
                    and re.fullmatch(f"'[01x]{{{width}}}'", pattern)
                    and re.fullmatch(f"'[01]{{{width}}}'", advisory)):
                raise ValueError(f"invalid A64 encoding range or bit pattern: {field}")
            for offset, (digit, soft) in enumerate(zip(pattern[1:-1], advisory[1:-1])):
                if digit == "x" or soft == "1":
                    continue
                bit = 1 << (start + width - 1 - offset)
                if mask & bit and bool(value & bit) != (digit == "1"):
                    raise ValueError("contradictory inherited A64 encoding")
                mask |= bit
                if digit == "1":
                    value |= bit
    return {"mask": mask, "value": value}


def inventory(document, profile):
    if not isinstance(document, dict) or document.get("_type") != "Instruction.Instructions":
        raise ValueError("unexpected AARCHMRS schema")
    instructions = document.get("instructions")
    if not isinstance(instructions, list) or any(not isinstance(node, dict) for node in instructions):
        raise ValueError("unexpected AARCHMRS schema")
    roots = [node for node in instructions if node.get("name") == "A64"]
    if (len(roots) != 1 or roots[0].get("_type") != "Instruction.InstructionSet"
            or type(roots[0].get("read_width")) is not int
            or roots[0]["read_width"] != 32):
        raise ValueError("expected exactly one 32-bit A64 root")
    rows, seen = [], set()
    excluded = {"FEAT_" + name for name in profile.get("capability_policy", {}).get("excluded", [])}
    allowed = {"Instruction.InstructionSet", "Instruction.InstructionGroup",
               "Instruction.Instruction", "Instruction.InstructionAlias",
               "Instruction.InstructionInstance"}
    def walk(node, path, constraints, encodings, operation):
        kind = node.get("_type")
        if not isinstance(kind, str) or kind not in allowed:
            raise ValueError(f"unknown instruction node: {kind!r}")
        name = node.get("name")
        if not isinstance(name, str):
            raise ValueError("invalid A64 node name")
        path = path + [name]
        if node.get("condition") is not None:
            constraints = constraints + [node["condition"]]
        if node.get("encoding") is not None:
            encodings = encodings + [node["encoding"]]
        local_operation = node.get("operation_id")
        if local_operation is not None and not isinstance(local_operation, str):
            raise ValueError("invalid A64 operation_id: expected string or null")
        operation = local_operation or operation
        if kind in {"Instruction.Instruction", "Instruction.InstructionAlias",
                    "Instruction.InstructionInstance"}:
            identity = {"path":path,"kind":kind,"encodings":encodings,
                        "conditions":constraints,"operation":operation}
            uid = "a64:" + hashlib.sha256(canonical(identity)).hexdigest()[:24]
            if uid in seen:
                raise ValueError("duplicate A64 identity " + uid)
            seen.add(uid)
            rows.append({"id":uid, **identity,
                         "fixed_bits":fixed_bits(encodings),
                         "assembly":node.get("assembly"),
                         "assertions":node.get("assertions"),
                         "metadata":{k:v for k,v in node.items() if k not in
                            {"children","encoding","condition","assembly","assertions"}},
                         "target_state":("excluded" if any([ruled_out(c, excluded) for c in constraints])
                                         else "unclassified")})
        children = node.get("children", [])
        if not isinstance(children, list) or any(not isinstance(child, dict) for child in children):
            raise ValueError("invalid A64 children")
        for child in children:
            walk(child,path,constraints,encodings,operation)
    walk(roots[0],[],[],[],None)
    if not rows:
        raise ValueError("empty A64 inventory")
    rows.sort(key=lambda x:x["id"])
    return {"schema_version":1,"architecture":"A64","profile":profile,
            "source_sha256":hashlib.sha256(canonical(document)).hexdigest(),
            "entry_count":len(rows),"forms":rows}

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root",type=Path,required=True)
    parser.add_argument("--profile",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    args=parser.parse_args()
    profile=json.loads(args.profile.read_text())
    revision=subprocess.check_output(["git","-C",str(args.source_root),"rev-parse","HEAD"],text=True).strip()
    if revision != profile["source"]["revision"]:
        raise ValueError("AARCHMRS revision mismatch")
    if subprocess.check_output(["git","-C",str(args.source_root),"status","--porcelain"],text=True).strip():
        raise ValueError("AARCHMRS checkout is not clean")
    document=json.loads((args.source_root/"Instructions.json").read_text())
    result=inventory(document,profile)
    args.output.parent.mkdir(parents=True,exist_ok=True)
    args.output.write_bytes(canonical(result)+b"\n")
    print("A64 inventory:",result["entry_count"],"instruction/alias/instance records;",
          sum(row["target_state"] == "excluded" for row in result["forms"]), "excluded by profile")
if __name__=="__main__":
    main()
