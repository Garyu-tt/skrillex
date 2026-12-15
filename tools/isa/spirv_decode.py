#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Frame SPIR-V binary instructions and annotate them with core catalog IDs."""

from __future__ import annotations

import argparse
from dataclasses import dataclass, fields, is_dataclass
import io
import json
import os
from pathlib import Path
import stat
import struct
import sys

if __package__:
    from .spirv_model import SpirvFormatError, parse_json_bytes
else:
    from spirv_model import SpirvFormatError, parse_json_bytes


MAGIC = 0x07230203
HEADER_BYTES = 20
MAX_MODULE_BYTES = 4 * 1024 * 1024
MAX_CATALOG_BYTES = 16 * 1024 * 1024
MAX_INSTRUCTIONS = 100_000
# Limit the ASCII JSON payload (excluding the final newline), not just inputs.
MAX_OUTPUT_BYTES = 64 * 1024 * 1024


@dataclass(frozen=True)
class Instruction:
    byte_offset: int
    word_count: int
    opcode: int
    catalog_id: str | None
    opname: str | None
    operand_words: tuple[int, ...]


@dataclass(frozen=True)
class Module:
    byte_order: str
    version_major: int
    version_minor: int
    generator: int
    id_bound: int
    instructions: tuple[Instruction, ...]


def catalog_opcodes(catalog: object) -> dict[int, tuple[str, str]]:
    entries = catalog.get("instructions") if isinstance(catalog, dict) else None
    if not isinstance(entries, list) or len(entries) > 65536:
        raise SpirvFormatError("invalid catalog instruction inventory")
    result: dict[int, tuple[str, str]] = {}
    for entry in entries:
        if not isinstance(entry, dict):
            raise SpirvFormatError("invalid catalog instruction record")
        opcode, identifier, name = (entry.get(field) for field in ("opcode", "id", "opname"))
        if (type(opcode) is not int or not 0 <= opcode <= 0xFFFF
                or identifier != f"spirv:opcode:{opcode}"
                or not isinstance(name, str) or not name.startswith("Op")
                or opcode in result):
            raise SpirvFormatError("invalid or duplicate catalog opcode record")
        result[opcode] = (identifier, name)
    return result


def decode_module(data: bytes, opcodes: dict[int, tuple[str, str]]) -> Module:
    if len(data) > MAX_MODULE_BYTES:
        raise SpirvFormatError("SPIR-V module exceeds the decoder byte limit")
    if len(data) < HEADER_BYTES or len(data) % 4:
        raise SpirvFormatError("SPIR-V module must contain a complete five-word header and whole words")

    if data[:4] == struct.pack("<I", MAGIC):
        byte_order, prefix = "little", "<"
    elif data[:4] == struct.pack(">I", MAGIC):
        byte_order, prefix = "big", ">"
    else:
        raise SpirvFormatError("invalid SPIR-V magic word")

    _, version, generator, bound, schema = struct.unpack_from(prefix + "5I", data)
    major, minor = (version >> 16) & 0xFF, (version >> 8) & 0xFF
    if version & 0xFF0000FF or major != 1 or minor > 6:
        raise SpirvFormatError(f"unsupported SPIR-V version word 0x{version:08x}")
    if not bound or schema:
        raise SpirvFormatError("SPIR-V header requires a nonzero id bound and zero schema")

    offset = HEADER_BYTES
    instructions = []
    word = struct.Struct(prefix + "I")
    while offset < len(data):
        if len(instructions) == MAX_INSTRUCTIONS:
            raise SpirvFormatError("SPIR-V module exceeds the decoder instruction limit")
        (first,) = word.unpack_from(data, offset)
        count, opcode = first >> 16, first & 0xFFFF
        end = offset + count * word.size
        if not count or end > len(data):
            raise SpirvFormatError(f"invalid instruction word count {count} at byte {offset}")
        identity = opcodes.get(opcode)
        identifier, name = identity if identity else (None, None)
        operands = struct.unpack_from(f"{prefix}{count - 1}I", data, offset + 4)
        instructions.append(Instruction(offset, count, opcode, identifier,
                                        name, operands))
        offset = end
    return Module(byte_order, major, minor, generator, bound, tuple(instructions))


def _read_input(path: Path, limit: int, kind: str) -> bytes:
    initial = path.stat()
    if not stat.S_ISREG(initial.st_mode):
        raise SpirvFormatError(f"SPIR-V {kind} must be a regular file")
    if initial.st_size > limit:
        raise SpirvFormatError(f"SPIR-V {kind} exceeds the decoder byte limit")
    flags = os.O_RDONLY | getattr(os, "O_BINARY", 0) | getattr(os, "O_NONBLOCK", 0)
    fd = os.open(path, flags)
    primary = None
    try:
        opened = os.fstat(fd)
        if not stat.S_ISREG(opened.st_mode):
            raise SpirvFormatError(f"SPIR-V {kind} must be a regular file")
        if (initial.st_dev, initial.st_ino) != (opened.st_dev, opened.st_ino):
            raise SpirvFormatError(f"SPIR-V {kind} changed before reading")
        if (initial.st_size, initial.st_mtime_ns, initial.st_ctime_ns) != (
                opened.st_size, opened.st_mtime_ns, opened.st_ctime_ns):
            raise SpirvFormatError(f"SPIR-V {kind} changed before reading")
        if opened.st_size > limit:
            raise SpirvFormatError(f"SPIR-V {kind} exceeds the decoder byte limit")
        read_error = None
        try:
            with os.fdopen(fd, "rb", closefd=False) as stream:
                try:
                    data = stream.read(limit + 1)
                    if len(data) > limit:
                        raise SpirvFormatError(f"SPIR-V {kind} exceeds the decoder byte limit")
                    if len(data) != opened.st_size:
                        raise SpirvFormatError(f"SPIR-V {kind} changed or was incompletely read")
                except (OSError, SpirvFormatError) as error:
                    read_error = error
                    raise
        except OSError as cleanup:
            if read_error is not None and cleanup is not read_error:
                raise SpirvFormatError(
                    f"SPIR-V {kind}: {read_error}; stream cleanup failed: {cleanup}"
                ) from read_error
            raise
        after = os.fstat(fd)
        if (not stat.S_ISREG(after.st_mode)
                or (after.st_dev, after.st_ino) != (opened.st_dev, opened.st_ino)):
            raise SpirvFormatError(f"SPIR-V {kind} changed or was incompletely read")
        if (after.st_size, after.st_mtime_ns, after.st_ctime_ns) != (
                opened.st_size, opened.st_mtime_ns, opened.st_ctime_ns):
            raise SpirvFormatError(f"SPIR-V {kind} changed or was incompletely read")
        final = path.stat()
        if (not stat.S_ISREG(final.st_mode)
                or (final.st_dev, final.st_ino) != (initial.st_dev, initial.st_ino)):
            raise SpirvFormatError(f"SPIR-V {kind} changed or was incompletely read")
        if (final.st_size, final.st_mtime_ns, final.st_ctime_ns) != (
                after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise SpirvFormatError(f"SPIR-V {kind} changed or was incompletely read")
        return data
    except (OSError, SpirvFormatError) as error:
        primary = error
        raise
    finally:
        try:
            os.close(fd)
        except OSError as cleanup:
            if primary is not None:
                raise SpirvFormatError(
                    f"SPIR-V {kind}: {primary}; descriptor cleanup failed: {cleanup}"
                ) from primary
            raise


def _encode_module(module: Module) -> str:
    # Project dataclasses lazily; asdict would copy every instruction before
    # the output budget can refuse even the first chunk.
    def project(value):
        if is_dataclass(value):
            # A single escaped catalog name can exceed the remaining budget
            # before iterencode yields its chunk. Count only when necessary,
            # using bounded slices and the same ASCII escaping as the encoder.
            if isinstance(value, Instruction) and value.opname is not None:
                name = value.opname
                remaining = MAX_OUTPUT_BYTES - size
                if 2 + len(name) * 12 > remaining:
                    encoded = 2
                    for start in range(0, len(name), 4096):
                        encoded += len(json.dumps(name[start:start + 4096],
                                                  ensure_ascii=True)) - 2
                        if encoded > remaining:
                            raise SpirvFormatError("SPIR-V module exceeds the decoder JSON output byte limit")
            return {field.name: getattr(value, field.name) for field in fields(value)}
        raise TypeError(f"unsupported decoder JSON value: {type(value).__name__}")

    # ASCII JSON: character count is also the encoded byte count.
    with io.StringIO() as output:
        size = 0
        for chunk in json.JSONEncoder(ensure_ascii=True, default=project).iterencode(module):
            size += len(chunk)
            if size > MAX_OUTPUT_BYTES:
                raise SpirvFormatError("SPIR-V module exceeds the decoder JSON output byte limit")
            output.write(chunk)
        return output.getvalue()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--catalog", type=Path, required=True)
    parser.add_argument("module", type=Path)
    args = parser.parse_args(argv)
    try:
        catalog = _read_input(args.catalog, MAX_CATALOG_BYTES, "catalog")
        opcodes = catalog_opcodes(parse_json_bytes(catalog, str(args.catalog)))
        data = _read_input(args.module, MAX_MODULE_BYTES, "module")
        module = decode_module(data, opcodes)
        print(_encode_module(module))
    except (OSError, RecursionError, SpirvFormatError) as error:
        print(f"SPIR-V decode error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
