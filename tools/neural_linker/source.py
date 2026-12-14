#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fresh, fail-closed source certificates for Neural Linker tasks.

The Python learner never decodes x86 and never accepts a caller-authored
semantic graph.  It sends the exact in-memory bytes and guest PC to the C
adapter, then validates the adapter's field-wise JSON projection before the
graph can enter synthesis.
"""

from __future__ import annotations

from hashlib import sha256
import json
import os
from pathlib import Path
import re
import struct
import subprocess
from typing import Any

from tools.superopt.bitwise import (
    RewriteError,
    direct_instruction_count,
    parse_graph,
    truth_table,
)

SOURCE_CERTIFICATE_FORMAT = "skrillex.x64-neural-source-certificate.v1"
SOURCE_ADAPTER = "skrillex.source-adapter.x64-usir.v1"
SOURCE_PROJECTOR = "skrillex.source-projector.register-bitwise.v1"
SOURCE_USIR_CONTRACT = "skrillex.usir-machine-semantics.v1"
SOURCE_CERTIFICATE_ABI = 1
SOURCE_BYTE_LIMIT = 64 * 15
SOURCE_OUTPUT_LIMIT = 64 * 1024
SOURCE_TIMEOUT_SECONDS = 10
_REQUEST_MAGIC = b"SKRNSRC1"
_HEX32 = re.compile(r"[0-9a-f]{8}")
_HEX16 = re.compile(r"[0-9a-f]{4}")
_DIGEST = re.compile(r"[0-9a-f]{64}")
_INPUTS = ("x", "y", "z")

_CERTIFICATE_FIELDS = {
    "abi_version", "source_byte_count", "source_sha256", "usir_sha256", "guest_pc",
    "next_pc", "truth_table", "direct_cost", "source_instruction_count",
    "usir_instruction_count", "input_count", "input_registers",
    "output_register", "width", "flag_policy", "effects", "graph",
}
_EFFECT_FIELDS = {
    "register_dependencies", "register_writes", "flag_dependencies",
    "flag_writes", "flag_undefined",
}
_DEFERRED_FIELDS = {
    "format", "status", "reason", "lift_status", "lift_end",
    "bytes_consumed", "needs_more", "stop_offset",
    "failing_usir_instruction",
}


class SourceCertificateError(ValueError):
    """The source adapter failed or returned a malformed certificate."""


class SourceDeferredError(SourceCertificateError):
    """The source was lifted but is outside the current proof capability."""

    def __init__(self, result: dict[str, Any]):
        self.result = result
        super().__init__(f"source certificate deferred: {result['reason']}")


def _unique_pairs(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result: dict[str, object] = {}
    for key, value in pairs:
        if key in result:
            raise SourceCertificateError(f"duplicate source JSON key {key}")
        result[key] = value
    return result


def _reject_constant(value: str) -> None:
    raise SourceCertificateError(f"invalid source JSON constant {value}")


def _parse_source_int(value: str) -> int:
    # All certificate integers fit within 64 bits; bound conversion before int().
    if len(value.removeprefix("-")) > 20:
        raise SourceCertificateError("source JSON integer exceeds 20 digits")
    return int(value)


def _reject_source_float(value: str) -> None:
    raise SourceCertificateError("source JSON floating-point number is unsupported")


def _bounded_int(value: object, name: str, maximum: int) -> int:
    if type(value) is not int or not 0 <= value <= maximum:
        raise SourceCertificateError(f"source certificate {name} is invalid")
    return value


def _resolve_certifier(certifier: str | os.PathLike[str]) -> Path:
    path = Path(certifier)
    candidates = ([path.with_suffix(".exe"), path]
                  if os.name == "nt" and not path.suffix else [path])
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    raise SourceCertificateError(f"source certifier does not exist: {path}")


def _decode_result(data: bytes) -> dict[str, Any]:
    if not data or len(data) > SOURCE_OUTPUT_LIMIT:
        raise SourceCertificateError("source certifier output has invalid size")
    try:
        result = json.loads(data.decode("utf-8"),
                            object_pairs_hook=_unique_pairs,
                            parse_constant=_reject_constant,
                            parse_int=_parse_source_int,
                            parse_float=_reject_source_float)
    except (UnicodeError, json.JSONDecodeError, RecursionError) as error:
        raise SourceCertificateError(
            f"source certifier returned invalid JSON: {error}") from error
    if type(result) is not dict:
        raise SourceCertificateError("source certifier result must be an object")
    return result


def _validate_source_input(x86_bytes: bytes, guest_pc: int) -> None:
    if (type(x86_bytes) is not bytes or
            not 1 <= len(x86_bytes) <= SOURCE_BYTE_LIMIT):
        raise SourceCertificateError("x86 source must be bounded nonempty bytes")
    if (type(guest_pc) is not int or guest_pc < 0 or
            guest_pc > (1 << 64) - 1 - len(x86_bytes)):
        raise SourceCertificateError("source guest PC is outside the 64-bit range")


def probe_x64_source(x86_bytes: bytes, guest_pc: int,
                     certifier: str | os.PathLike[str]) -> dict[str, Any]:
    """Run the C adapter once over the exact supplied bytes.

    The request is an in-memory binary envelope, so the helper never reopens a
    mutable task path.  Exit code 2 is the expected structured-defer path.
    """
    _validate_source_input(x86_bytes, guest_pc)
    executable = _resolve_certifier(certifier)
    request = (_REQUEST_MAGIC + struct.pack("<QI", guest_pc, len(x86_bytes)) +
               x86_bytes)
    try:
        completed = subprocess.run(
            [str(executable)], input=request, capture_output=True,
            timeout=SOURCE_TIMEOUT_SECONDS, check=False,
        )
    except (OSError, subprocess.SubprocessError) as error:
        raise SourceCertificateError(
            f"cannot execute source certifier: {error}") from error
    if completed.stderr:
        raise SourceCertificateError("source certifier wrote unexpected diagnostics")
    result = _decode_result(completed.stdout)
    status = result.get("status")
    if completed.returncode == 0 and status == "certified":
        return validate_x64_certificate(result, x86_bytes, guest_pc)
    if completed.returncode == 2 and status == "deferred":
        return validate_x64_deferred(result, len(x86_bytes))
    raise SourceCertificateError(
        f"source certifier failed closed (exit {completed.returncode}, "
        f"status {status!r})")


def certify_x64_source(x86_bytes: bytes, guest_pc: int,
                       certifier: str | os.PathLike[str]) -> dict[str, Any]:
    result = probe_x64_source(x86_bytes, guest_pc, certifier)
    if result["status"] != "certified":
        raise SourceDeferredError(result)
    return result


def validate_x64_deferred(raw: object, source_size: int) -> dict[str, Any]:
    if type(source_size) is not int or not 1 <= source_size <= SOURCE_BYTE_LIMIT:
        raise SourceCertificateError("deferred source size is outside the supported range")
    if (type(raw) is not dict or
            any(type(key) is not str for key in raw) or
            set(raw) != _DEFERRED_FIELDS):
        raise SourceCertificateError("deferred source result has unknown fields")
    if (any(type(raw[field]) is not str for field in
            ("format", "status", "reason", "lift_status")) or
            raw["format"] != SOURCE_CERTIFICATE_FORMAT or
            raw["status"] != "deferred" or
            not raw["reason"] or
            len(raw["reason"]) > 96 or
            not raw["lift_status"] or len(raw["lift_status"]) > 96):
        raise SourceCertificateError("deferred source identity is invalid")
    _bounded_int(raw["lift_end"], "lift_end", 255)
    consumed = _bounded_int(raw["bytes_consumed"], "bytes_consumed", source_size)
    _bounded_int(raw["needs_more"], "needs_more", 1)
    _bounded_int(raw["stop_offset"], "stop_offset", source_size)
    failing = raw["failing_usir_instruction"]
    if failing is not None:
        _bounded_int(failing, "failing_usir_instruction", 4095)
    if consumed > source_size:
        raise SourceCertificateError("deferred source consumed beyond its input")
    return raw


def validate_x64_certificate(raw: object, x86_bytes: bytes,
                             guest_pc: int) -> dict[str, Any]:
    _validate_source_input(x86_bytes, guest_pc)
    if (type(raw) is not dict or
            any(type(key) is not str for key in raw) or
            set(raw) != {"format", "status", "certificate"} or
            type(raw["format"]) is not str or
            raw["format"] != SOURCE_CERTIFICATE_FORMAT or
            type(raw["status"]) is not str or raw["status"] != "certified"):
        raise SourceCertificateError("source certificate envelope is invalid")
    certificate = raw["certificate"]
    if type(certificate) is not dict or set(certificate) != _CERTIFICATE_FIELDS:
        raise SourceCertificateError("source certificate has unknown fields")
    if (type(certificate["abi_version"]) is not int or
            certificate["abi_version"] != SOURCE_CERTIFICATE_ABI):
        raise SourceCertificateError("source certificate ABI is unsupported")
    if (type(certificate["source_byte_count"]) is not int or
            certificate["source_byte_count"] != len(x86_bytes)):
        raise SourceCertificateError("source certificate byte count mismatch")
    digest = certificate["source_sha256"]
    if (not isinstance(digest, str) or not _DIGEST.fullmatch(digest) or
            digest != sha256(x86_bytes).hexdigest()):
        raise SourceCertificateError("source certificate digest mismatch")
    usir_digest = certificate["usir_sha256"]
    if (not isinstance(usir_digest, str) or
            not _DIGEST.fullmatch(usir_digest) or usir_digest == "0" * 64):
        raise SourceCertificateError("source certificate USIR digest is invalid")
    if (type(certificate["guest_pc"]) is not int or
            certificate["guest_pc"] != guest_pc):
        raise SourceCertificateError("source certificate guest PC mismatch")
    if (type(certificate["next_pc"]) is not int or
            certificate["next_pc"] != guest_pc + len(x86_bytes)):
        raise SourceCertificateError("source certificate next PC mismatch")
    source_instructions = _bounded_int(
        certificate["source_instruction_count"], "source_instruction_count", 64)
    if source_instructions == 0:
        raise SourceCertificateError("source certificate has no instructions")
    usir_instructions = _bounded_int(
        certificate["usir_instruction_count"], "usir_instruction_count", 4096)
    if usir_instructions == 0:
        raise SourceCertificateError("source certificate has no USIR")
    input_count = _bounded_int(certificate["input_count"], "input_count", 3)
    if input_count == 0:
        raise SourceCertificateError("source certificate has no inputs")
    registers = certificate["input_registers"]
    if (type(registers) is not list or len(registers) != input_count or
            any(type(item) is not int or not 0 <= item < 32 for item in registers) or
            len(set(registers)) != input_count):
        raise SourceCertificateError("source input-register mapping is invalid")
    output = _bounded_int(certificate["output_register"], "output_register", 31)
    if (type(certificate["width"]) is not int or
            certificate["width"] != 64):
        raise SourceCertificateError("source certificate width is unsupported")
    if certificate["flag_policy"] != "x86-logical-result-v1":
        raise SourceCertificateError("source flag policy is unsupported")
    effects = certificate["effects"]
    if type(effects) is not dict or set(effects) != _EFFECT_FIELDS:
        raise SourceCertificateError("source effect summary is invalid")
    for field in ("register_dependencies", "register_writes"):
        if not isinstance(effects[field], str) or not _HEX32.fullmatch(effects[field]):
            raise SourceCertificateError(f"source effect {field} is invalid")
    for field in ("flag_dependencies", "flag_writes", "flag_undefined"):
        if not isinstance(effects[field], str) or not _HEX16.fullmatch(effects[field]):
            raise SourceCertificateError(f"source effect {field} is invalid")
    expected_dependencies = sum(1 << register for register in registers)
    if int(effects["register_dependencies"], 16) != expected_dependencies:
        raise SourceCertificateError("source register dependencies disagree with inputs")
    if int(effects["register_writes"], 16) != 1 << output:
        raise SourceCertificateError("source register effects disagree with output")
    if (int(effects["flag_dependencies"], 16) != 0 or
            int(effects["flag_writes"], 16) != 0x3f or
            int(effects["flag_undefined"], 16) != 0x04):
        raise SourceCertificateError("source logical-flag effect contract is invalid")
    try:
        graph = parse_graph(certificate["graph"])
    except (RewriteError, TypeError) as error:
        raise SourceCertificateError(f"source graph is invalid: {error}") from error
    if graph.inputs != _INPUTS[:input_count]:
        raise SourceCertificateError("source graph input signature is invalid")
    rows = 1 << input_count
    truth = _bounded_int(certificate["truth_table"], "truth_table",
                         (1 << rows) - 1)
    if truth_table(graph) != truth:
        raise SourceCertificateError("source truth table disagrees with graph")
    cost = _bounded_int(certificate["direct_cost"], "direct_cost", 64)
    if direct_instruction_count(graph) != cost:
        raise SourceCertificateError("source cost disagrees with graph")
    return raw


def source_certificate_id(certificate: dict[str, Any], x86_bytes: bytes) -> str:
    """Identity of one exact source instance and its adapter contract."""
    from .factory import (
        factory_certificate_from_x64,
        source_certificate_id as factory_source_certificate_id,
    )
    factory_certificate = factory_certificate_from_x64(
        x86_bytes, certificate,
        source_adapter_contract=SOURCE_ADAPTER,
        source_projector_contract=SOURCE_PROJECTOR,
        usir_contract=SOURCE_USIR_CONTRACT,
    )
    return factory_source_certificate_id(factory_certificate)
