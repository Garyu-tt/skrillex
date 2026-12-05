#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Export every XED entry and its independently tracked implementation gaps."""
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import sys
import stat
from tempfile import NamedTemporaryFile

try:
    from .coverage import STAGES, STATES, validate_support
    from .xed_model import XedFormatError, load_json
except ImportError:
    from coverage import STAGES, STATES, validate_support
    from xed_model import XedFormatError, load_json


def build_gap_matrix(catalog, support, repo_root):
    counts = validate_support(catalog, support, repo_root.resolve())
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



def _reject_input_alias(output, *inputs):
    # A generated report must not replace either source, including aliases.
    try:
        resolved = output.resolve()
        for source in inputs:
            if resolved == source.resolve():
                raise XedFormatError("gap matrix output aliases an input: " + str(source))
            try:
                same = output.samefile(source)
            except FileNotFoundError:
                same = False
            if same:
                raise XedFormatError("gap matrix output aliases an input: " + str(source))
    except RuntimeError as error:
        raise XedFormatError("cannot resolve gap matrix output or input path") from error


def _publish_report(output, report):
    """Publish complete JSON by replacing a regular output, never a partial file."""
    payload = json.dumps(report, indent=2, sort_keys=True) + "\n"
    output.parent.mkdir(parents=True, exist_ok=True)
    try:
        mode = output.lstat().st_mode
    except FileNotFoundError:
        pass
    else:
        if not stat.S_ISREG(mode):
            raise XedFormatError("gap matrix output must be a regular file")
    temporary_path = None
    try:
        with NamedTemporaryFile(mode="w", encoding="utf-8", newline="\n",
                                dir=output.parent, prefix=".gap-matrix-",
                                suffix=".tmp", delete=False) as temporary:
            temporary_path = Path(temporary.name)
            temporary.write(payload)
        temporary_path.replace(output)
    finally:
        if temporary_path is not None:
            temporary_path.unlink(missing_ok=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", required=True, type=Path)
    parser.add_argument("--support", required=True, type=Path)
    parser.add_argument("--repo-root", type=Path, default=Path.cwd())
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        _reject_input_alias(args.output, args.catalog, args.support)
        report = build_gap_matrix(load_json(args.catalog), load_json(args.support), args.repo_root)
        _publish_report(args.output, report)
    except (XedFormatError, KeyError, TypeError, ValueError, OSError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    print(f"Catalog scope {report['catalog_scope']}: {report['entry_count']} exact entries")
    for stage, counts in report["stage_counts"].items():
        print(stage + ": " + ", ".join(f"{key}={value}" for key, value in counts.items()))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
