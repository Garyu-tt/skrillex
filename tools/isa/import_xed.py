#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Import a pinned Intel XED snapshot into a deterministic JSON catalog."""

from __future__ import annotations

import argparse
from pathlib import Path
import re
import subprocess
import sys

try:
    from .xed_model import (
        XedFormatError,
        build_catalog,
        canonical_json_bytes,
        load_json,
        require_source_lock,
    )
except ImportError:  # Direct execution: python tools/isa/import_xed.py
    from xed_model import (  # type: ignore[no-redef]
        XedFormatError,
        build_catalog,
        canonical_json_bytes,
        load_json,
        require_source_lock,
    )


def _git_revision(root: Path) -> str | None:
    # A plain source snapshot may live inside a different Git worktree.
    # Only metadata at the selected XED root can identify its revision.
    try:
        (root / ".git").lstat()
    except FileNotFoundError:
        return None
    except OSError as error:
        raise XedFormatError(f"{root}: cannot inspect XED Git metadata: {error}") from error
    try:
        result = subprocess.run(
            ["git", "-C", str(root), "rev-parse", "--show-toplevel", "HEAD"],
            check=True,
            capture_output=True,
            text=True,
            encoding="utf-8",
        )
        lines = result.stdout.splitlines()
        if len(lines) != 2 or Path(lines[0]).resolve() != root.resolve():
            raise XedFormatError(f"{root}: Git worktree root does not match XED root")
        revision = lines[1]
        if not re.fullmatch(r"[0-9a-f]{40}", revision):
            raise XedFormatError(f"{root}: invalid XED Git HEAD revision")
        return revision
    except (OSError, subprocess.CalledProcessError, UnicodeError, RuntimeError) as error:
        raise XedFormatError(f"{root}: cannot verify XED Git revision: {error}") from error


def _write_or_check(data: bytes, output: Path | None, check: Path | None) -> None:
    if check is not None:
        if not check.is_file():
            raise XedFormatError(f"catalog check target does not exist: {check}")
        if check.read_bytes() != data:
            raise XedFormatError(f"catalog is stale: regenerate {check}")
        return
    assert output is not None
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)


def make_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--xed-root", required=True, type=Path)
    parser.add_argument("--source-lock", required=True, type=Path)
    parser.add_argument("--scope", choices=("base", "all"))
    destination = parser.add_mutually_exclusive_group(required=True)
    destination.add_argument("--output", type=Path)
    destination.add_argument("--check", type=Path)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = make_parser().parse_args(argv)
    try:
        source = require_source_lock(load_json(args.source_lock), args.source_lock)
        actual_revision = _git_revision(args.xed_root)
        expected_revision = str(source["revision"])
        if actual_revision is not None and actual_revision != expected_revision:
            raise XedFormatError(
                f"XED revision mismatch: lock has {expected_revision}, checkout has {actual_revision}"
            )
        scope = args.scope or str(source["default_scope"])
        catalog = build_catalog(args.xed_root.resolve(), source, scope)
        data = canonical_json_bytes(catalog)
        _write_or_check(data, args.output, args.check)
    except XedFormatError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    stats = catalog["statistics"]
    print(
        "Imported "
        f"{stats['catalogued_forms']} catalogued entries from "
        f"{stats['source_files']} files at {expected_revision} ({scope})."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
