#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate evidence-backed ISA support claims and render a compact summary."""

from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import sys

try:
    from .xed_model import XedFormatError, load_json
except ImportError:  # Direct execution: python tools/isa/coverage.py
    from xed_model import XedFormatError, load_json  # type: ignore[no-redef]


STAGES = ("decode", "semantics", "translation", "verification")
STATES = (
    "missing",
    "partial",
    "implemented_unverified",
    "verified",
    "unsupported_by_design",
)
_IMPLEMENTED_STATES = {"partial", "implemented_unverified", "verified"}


def _require_dict(value: object, where: str) -> dict[str, object]:
    if not isinstance(value, dict):
        raise XedFormatError(f"{where} must be a JSON object")
    return value


def _validate_evidence(evidence: object, where: str, repo_root: Path) -> list[str]:
    if not isinstance(evidence, list) or not all(
        isinstance(item, str) and item.strip() for item in evidence
    ):
        raise XedFormatError(f"{where}.evidence must be a list of non-empty strings")
    normalized = [str(item).strip() for item in evidence]
    for item in normalized:
        kind, separator, detail = item.partition(":")
        if not separator or kind not in {"test", "code", "command", "hardware", "external"}:
            raise XedFormatError(
                f"{where}: evidence must start with test:, code:, command:, hardware:, or external:"
            )
        if not detail.strip():
            raise XedFormatError(f"{where}: evidence detail must be non-empty")
        if kind in {"test", "code"}:
            relative = detail.split("::", 1)[0]
            if not relative or Path(relative).is_absolute():
                raise XedFormatError(f"{where}: evidence path does not exist: {relative}")
            try:
                candidate = (repo_root / relative).resolve()
            except (OSError, RuntimeError, ValueError) as error:
                raise XedFormatError(f"{where}: invalid evidence path: {relative!r}") from error
            try:
                candidate.relative_to(repo_root)
            except ValueError as error:
                raise XedFormatError(
                    f"{where}: evidence path escapes the repository: {relative}"
                ) from error
            try:
                is_file = candidate.is_file()
            except (OSError, ValueError) as error:
                raise XedFormatError(f"{where}: invalid evidence path: {relative!r}") from error
            if not is_file:
                raise XedFormatError(f"{where}: evidence path does not exist: {relative}")
    return normalized


def validate_support(
    catalog: dict[str, object],
    support: dict[str, object],
    repo_root: Path,
) -> dict[str, Counter[str]]:
    """Validate the overlay strictly and return complete per-stage counts."""

    if (type(catalog.get("schema_version")) is not int
            or catalog.get("schema_version") != 1 or catalog.get("architecture") != "x86"):
        raise XedFormatError("catalog must use x86 schema version 1")
    if catalog.get("catalog_state") != "catalogued":
        raise XedFormatError("catalog must explicitly use the catalogued state")
    if (type(support.get("schema_version")) is not int
            or support.get("schema_version") != 1 or support.get("architecture") != "x86"):
        raise XedFormatError("support overlay must use x86 schema version 1")
    allowed_support_keys = {
        "schema_version",
        "architecture",
        "catalog_source",
        "forms",
        "notes",
    }
    unexpected_support_keys = sorted(set(support) - allowed_support_keys)
    if unexpected_support_keys:
        raise XedFormatError(
            "support overlay has unexpected fields: "
            + ", ".join(unexpected_support_keys)
        )
    notes = support.get("notes", [])
    if not isinstance(notes, list) or not all(
        isinstance(note, str) and note.strip() for note in notes
    ):
        raise XedFormatError("support.notes must be a list of non-empty strings")
    catalog_source = _require_dict(catalog.get("source"), "catalog.source")
    support_source = _require_dict(support.get("catalog_source"), "support.catalog_source")
    for key in ("name", "revision"):
        for source, where in ((catalog_source, "catalog.source"),
                              (support_source, "support.catalog_source")):
            value = source.get(key)
            if not isinstance(value, str) or not value.strip():
                raise XedFormatError(f"{where}.{key} must be non-empty text")
        if support_source.get(key) != catalog_source.get(key):
            raise XedFormatError(f"support catalog_source.{key} does not match catalog")
    raw_forms = catalog.get("forms")
    if not isinstance(raw_forms, list):
        raise XedFormatError("catalog.forms must be a list")
    catalog_forms: dict[str, dict[str, object]] = {}
    for index, raw_form in enumerate(raw_forms):
        form = _require_dict(raw_form, f"catalog.forms[{index}]")
        form_id = form.get("id")
        if not isinstance(form_id, str) or not form_id.strip() or form_id in catalog_forms:
            raise XedFormatError(f"catalog contains invalid or duplicate form ID {form_id!r}")
        if form.get("state") != "catalogued":
            raise XedFormatError(f"{form_id}: imported forms must remain catalogued")
        catalog_forms[form_id] = form
    claims = _require_dict(support.get("forms"), "support.forms")
    unknown = sorted(set(claims) - set(catalog_forms))
    if unknown:
        raise XedFormatError(f"support overlay references unknown form IDs: {', '.join(unknown)}")
    counts = {stage: Counter({"missing": len(catalog_forms)}) for stage in STAGES}
    for form_id, raw_claim in sorted(claims.items()):
        claim = _require_dict(raw_claim, f"support.forms.{form_id}")
        allowed_claim_keys = set(STAGES) | {"comment"}
        unexpected = sorted(set(claim) - allowed_claim_keys)
        if unexpected:
            raise XedFormatError(
                f"{form_id}: unexpected support fields: {', '.join(unexpected)}"
            )
        missing_stages = [stage for stage in STAGES if stage not in claim]
        if missing_stages:
            raise XedFormatError(f"{form_id}: missing stages: {', '.join(missing_stages)}")
        states: dict[str, str] = {}
        for stage in STAGES:
            stage_claim = _require_dict(claim[stage], f"{form_id}.{stage}")
            unexpected_stage = sorted(set(stage_claim) - {"state", "evidence", "rationale"})
            if unexpected_stage:
                raise XedFormatError(
                    f"{form_id}.{stage}: unexpected fields: {', '.join(unexpected_stage)}"
                )
            state = stage_claim.get("state")
            if state not in STATES:
                raise XedFormatError(f"{form_id}.{stage}: invalid state {state!r}")
            evidence = _validate_evidence(
                stage_claim.get("evidence"), f"{form_id}.{stage}", repo_root
            )
            rationale = stage_claim.get("rationale")
            if rationale is not None and (not isinstance(rationale, str) or not rationale.strip()):
                raise XedFormatError(f"{form_id}.{stage}.rationale must be non-empty text")
            if state in _IMPLEMENTED_STATES and not evidence:
                raise XedFormatError(f"{form_id}.{stage}: {state} requires evidence")
            if state == "verified" and not any(
                item.startswith(("test:", "hardware:")) for item in evidence
            ):
                raise XedFormatError(
                    f"{form_id}.{stage}: verified requires test: or hardware: evidence"
                )
            if state == "missing" and evidence:
                raise XedFormatError(f"{form_id}.{stage}: missing state cannot claim evidence")
            if state == "unsupported_by_design" and not rationale:
                raise XedFormatError(
                    f"{form_id}.{stage}: unsupported_by_design requires a rationale"
                )
            states[stage] = str(state)
            counts[stage]["missing"] -= 1
            counts[stage][str(state)] += 1
        if states["translation"] in _IMPLEMENTED_STATES and (
            states["decode"] not in _IMPLEMENTED_STATES
            or states["semantics"] not in _IMPLEMENTED_STATES
        ):
            raise XedFormatError(
                f"{form_id}: translation cannot be implemented without decode and semantics"
            )
        if states["verification"] == "verified" and any(
            states[stage] != "verified" for stage in STAGES[:3]
        ):
            raise XedFormatError(
                f"{form_id}: full verification requires verified decode, semantics, and translation"
            )
    return counts


def _validate_inventory_statistics(catalog: dict[str, object]) -> dict[str, object]:
    """Do not render inventory totals that disagree with the catalog entries."""
    statistics = _require_dict(catalog.get("statistics"), "catalog.statistics")
    forms = catalog.get("forms")
    files = catalog.get("instruction_files")
    if not isinstance(forms, list) or not isinstance(files, list):
        raise XedFormatError("catalog forms and instruction_files must be lists")
    iclasses: set[str] = set()
    extensions: Counter[str] = Counter()
    with_iform = repeated_patterns = imported_records = 0
    for index, raw_form in enumerate(forms):
        form = _require_dict(raw_form, f"catalog.forms[{index}]")
        iclass = form.get("iclass")
        extension = form.get("extension")
        iforms, patterns, provenance = (form.get(key) for key in ("iforms", "patterns", "provenance"))
        if (not isinstance(iclass, str) or not isinstance(extension, (str, type(None)))
                or not isinstance(iforms, list) or not isinstance(patterns, list)
                or not isinstance(provenance, list) or not provenance):
            raise XedFormatError(f"catalog.forms[{index}]: invalid inventory fields")
        iclasses.add(iclass)
        extensions[extension or "UNSPECIFIED"] += 1
        with_iform += bool(iforms)
        repeated_patterns += len(patterns) > 1
        imported_records += len(provenance)
    skipped = statistics.get("skipped_non_instruction_records")
    if type(skipped) is not int or skipped < 0:
        raise XedFormatError("catalog.statistics.skipped_non_instruction_records must be a nonnegative integer")
    expected = {
        "source_files": len(files),
        "parsed_records": imported_records + skipped,
        "catalogued_forms": len(forms),
        "unique_iclasses": len(iclasses),
        "forms_with_iform": with_iform,
        "forms_without_iform": len(forms) - with_iform,
        "forms_with_repeated_patterns": repeated_patterns,
    }
    for key, count in expected.items():
        actual = statistics.get(key)
        if type(actual) is not int or actual != count:
            raise XedFormatError(f"catalog.statistics.{key} disagrees with inventory")
    raw_extensions = _require_dict(statistics.get("extensions"), "catalog.statistics.extensions")
    if any(type(count) is not int for count in raw_extensions.values()) or raw_extensions != dict(extensions):
        raise XedFormatError("catalog.statistics.extensions disagrees with inventory")
    return statistics


def render_summary(
    catalog: dict[str, object],
    support: dict[str, object],
    counts: dict[str, Counter[str]],
) -> str:
    source = _require_dict(catalog["source"], "catalog.source")
    statistics = _validate_inventory_statistics(catalog)
    extensions_raw = _require_dict(statistics["extensions"], "catalog.statistics.extensions")
    extensions = sorted(
        ((str(name), int(count)) for name, count in extensions_raw.items()),
        key=lambda item: (-item[1], item[0]),
    )
    top_extensions = extensions[:12]
    other_count = sum(count for _, count in extensions[12:])
    lines = [
        "# Generated x86 ISA catalog and coverage summary",
        "",
        "> Generated by `tools/isa/coverage.py`. Do not edit by hand.",
        "",
        "Intel XED is used only as encoding and architectural metadata. Cataloguing an XED entry does not prove that Skrillex decodes, executes, translates, or fully verifies every encoding alternative it contains.",
        "",
        "## Pinned source",
        "",
        "| Field | Value |",
        "|---|---|",
        f"| Project | {source['name']} |",
        f"| Revision | `{source['revision']}` |",
        f"| License | {source['license']} |",
        f"| Scope | {catalog['scope']} |",
        "",
        "## Catalog inventory",
        "",
        "| Metric | Count |",
        "|---|---:|",
        f"| XED instruction files | {statistics['source_files']} |",
        f"| Parsed brace records | {statistics['parsed_records']} |",
        f"| Catalogued XED entries | {statistics['catalogued_forms']} |",
        f"| Distinct ICLASS names | {statistics['unique_iclasses']} |",
        f"| Entries with explicit IFORM | {statistics['forms_with_iform']} |",
        f"| Entries without explicit IFORM | {statistics['forms_without_iform']} |",
        f"| Entries retaining repeated PATTERN fields | {statistics['forms_with_repeated_patterns']} |",
        "",
        "## Evidence-backed implementation stages",
        "",
        "Unlisted catalog entries are counted as `missing`. Claims are keyed by stable entry ID; no support is inferred from an instruction mnemonic or from untested alternatives in the same entry.",
        "",
        "| Stage | Missing | Partial | Implemented, unverified | Verified | Unsupported by design |",
        "|---|---:|---:|---:|---:|---:|",
    ]
    for stage in STAGES:
        label = "Full verification" if stage == "verification" else stage.capitalize()
        row = counts[stage]
        lines.append(
            f"| {label} | {row['missing']} | {row['partial']} | "
            f"{row['implemented_unverified']} | {row['verified']} | "
            f"{row['unsupported_by_design']} |"
        )
    lines.extend(
        [
            "",
            "## Largest extension groups",
            "",
            "| XED extension | Catalogued entries |",
            "|---|---:|",
        ]
    )
    for name, count in top_extensions:
        lines.append(f"| {name} | {count} |")
    if other_count:
        lines.append(f"| Other extension groups | {other_count} |")
    notes = support.get("notes", [])
    lines.extend(
        [
            "",
            "## Interpretation",
            "",
            "- `catalogued` means only that the pinned XED record was imported reproducibly.",
            "- `verified` requires concrete evidence in `isa/x86/support.json`.",
            "- XED does not supply executable operational semantics; semantic and translation stages require separate implementations and tests.",
        ]
    )
    if isinstance(notes, list):
        for note in notes:
            if isinstance(note, str) and note.strip():
                lines.append(f"- {note.strip()}")
    return "\n".join(lines) + "\n"


def make_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", required=True, type=Path)
    parser.add_argument("--support", required=True, type=Path)
    parser.add_argument("--repo-root", type=Path, default=Path.cwd())
    destination = parser.add_mutually_exclusive_group(required=True)
    destination.add_argument("--output", type=Path)
    destination.add_argument("--check", type=Path)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = make_parser().parse_args(argv)
    try:
        catalog = _require_dict(load_json(args.catalog), "catalog")
        support = _require_dict(load_json(args.support), "support")
        counts = validate_support(catalog, support, args.repo_root.resolve())
        rendered = render_summary(catalog, support, counts).encode("utf-8")
        target = args.check or args.output
        assert target is not None
        if args.check:
            if not target.is_file() or target.read_bytes() != rendered:
                raise XedFormatError(f"coverage summary is stale: regenerate {target}")
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(rendered)
    except (XedFormatError, KeyError, TypeError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    print(f"Validated {len(support['forms'])} evidence-backed entry claims.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
