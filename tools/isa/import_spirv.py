#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Import the pinned Khronos SPIR-V core JSON grammar."""

from __future__ import annotations

import argparse
from pathlib import Path
import subprocess
import sys

try:
    from .spirv_model import (
        SpirvFormatError,
        build_catalog,
        canonical_json_bytes,
        load_json,
        require_source_lock,
    )
except ImportError:  # Direct execution: python tools/isa/import_spirv.py
    from spirv_model import (  # type: ignore[no-redef]
        SpirvFormatError,
        build_catalog,
        canonical_json_bytes,
        load_json,
        require_source_lock,
    )


def _git_revision(root: Path) -> str | None:
    try:
        result = subprocess.run(
            ["git", "-C", str(root), "rev-parse", "HEAD"],
            check=True,
            capture_output=True,
            text=True,
        )
    except (OSError, subprocess.CalledProcessError):
        return None
    return result.stdout.strip().lower()


def make_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--spirv-headers-root", required=True, type=Path)
    parser.add_argument("--source-lock", required=True, type=Path)
    destination = parser.add_mutually_exclusive_group(required=True)
    destination.add_argument("--output", type=Path)
    destination.add_argument("--check", type=Path)
    return parser


def main(argv: list[str] | None = None) -> int:
    args = make_parser().parse_args(argv)
    try:
        source = require_source_lock(load_json(args.source_lock), args.source_lock)
        actual_revision = _git_revision(args.spirv_headers_root)
        expected_revision = str(source["revision"])
        if actual_revision is not None and actual_revision != expected_revision:
            raise SpirvFormatError(
                "SPIRV-Headers revision mismatch: "
                f"lock has {expected_revision}, checkout has {actual_revision}"
            )
        catalog = build_catalog(args.spirv_headers_root.resolve(), source)
        data = canonical_json_bytes(catalog)
        target = args.check or args.output
        assert target is not None
        try:
            if args.check:
                if not target.is_file() or target.read_bytes() != data:
                    raise SpirvFormatError(f"SPIR-V catalog is stale: regenerate {target}")
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(data)
        except OSError as error:
            raise SpirvFormatError(f"catalog I/O failed: {error}") from error
    except SpirvFormatError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    statistics = catalog["statistics"]
    grammar = catalog["grammar"]
    print(
        f"Imported {statistics['instructions']} SPIR-V instructions, "
        f"{statistics['operand_kinds']} operand kinds, and "
        f"{statistics['enumerants']} enumerants from grammar "
        f"{grammar['major_version']}.{grammar['minor_version']}.{grammar['revision']}."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
