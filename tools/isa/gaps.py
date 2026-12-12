#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Export every XED entry and its independently tracked implementation gaps."""
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import sys

try:
    from .coverage import STAGES, STATES, validate_support
    from .xed_model import XedFormatError, load_json
except ImportError:
    from coverage import STAGES, STATES, validate_support
    from xed_model import XedFormatError, load_json


def build_gap_matrix(catalog, support, repo_root, *, local_paths=None):
    counts = validate_support(catalog, support, repo_root.resolve(), local_paths=local_paths)
    rows = []
    groups = {}
    for form in sorted(catalog["forms"], key=lambda f: (
            str(f.get("extension") or "UNSPECIFIED"), str(f.get("category") or "UNSPECIFIED"),
            f["iclass"], f["id"])):
        claim = support["forms"].get(form["id"], {})
        extension = str(form.get("extension") or "UNSPECIFIED")
        category = str(form.get("category") or "UNSPECIFIED")
        group = groups.setdefault((extension, category), {
            "entries": 0, "stages": {stage: Counter() for stage in STAGES}})
        group["entries"] += 1
        stages = {}
        for stage in STAGES:
            evidence = claim.get(stage, {"state": "missing", "evidence": []})
            stages[stage] = dict(evidence)
            group["stages"][stage][evidence["state"]] += 1
        rows.append({
            "id": form["id"],
            "iclass": form["iclass"],
            "iforms": form.get("iforms", []),
            "extension": extension, "category": category,
            "isa_set": form.get("isa_set"),
            "patterns": form.get("patterns", []),
            "operands": form.get("operands", []),
            "flags": form.get("flags", []),
            "attributes": form.get("attributes", []),
            "provenance": form.get("provenance", []),
            "stages": stages,
            "work_stages": [s for s in STAGES if stages[s]["state"] in
                            {"missing", "partial", "implemented_unverified"}],
            "excluded_stages": [s for s in STAGES if stages[s]["state"] == "unsupported_by_design"],
            "comment": claim.get("comment"),
        })

    def complete(counters):
        return {stage: {state: counters[stage][state] for state in STATES} for stage in STAGES}

    return {
        "schema_version": 1,
        "architecture": "x86",
        "catalog_scope": catalog["scope"],
        "catalog_source": catalog["source"],
        "entry_count": len(rows),
        "stage_counts": complete(counts),
        "families": [{"extension": ext, "category": cat, "entries": group["entries"],
                      "stage_counts": complete(group["stages"])}
                     for (ext, cat), group in sorted(groups.items())],
        "forms": rows,
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", required=True, type=Path)
    parser.add_argument("--support", required=True, type=Path)
    parser.add_argument("--repo-root", type=Path, default=Path.cwd())
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        local_paths: set[Path] = set()
        report = build_gap_matrix(load_json(args.catalog), load_json(args.support), args.repo_root,
                                  local_paths=local_paths)
        # Protect the input catalog and evidence overlay from accidental overwrite,
        # including existing symlink and hardlink aliases.
        if args.output.exists() and any(args.output.samefile(source)
                                        for source in (args.catalog, args.support)):
            raise XedFormatError("output must not alias the catalog or support input")
        if args.output.exists() and any(args.output.samefile(path) for path in sorted(local_paths)):
            raise XedFormatError("output must not alias validated evidence")
        # Refuse special files and dangling links before opening for writing.
        if (args.output.exists() or args.output.is_symlink()) and not args.output.is_file():
            raise XedFormatError("output must be a regular file")
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(report, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    except (XedFormatError, KeyError, TypeError, ValueError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    print(f"Catalog scope {report['catalog_scope']}: {report['entry_count']} exact entries")
    for stage, counts in report["stage_counts"].items():
        print(stage + ": " + ", ".join(f"{key}={value}" for key, value in counts.items()))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
