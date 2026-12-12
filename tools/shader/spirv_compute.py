#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Translate one rigorously bounded SPIR-V compute subset to UAM GLSL/DKSH."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.isa.spirv_decode import (  # noqa: E402
    MAX_MODULE_BYTES,
    Instruction,
    Module,
    decode_module,
)
from tools.isa.spirv_model import SpirvFormatError  # noqa: E402


class TranslationError(ValueError):
    """The module is validly framed but outside the accepted semantic subset."""


OP = {
    "MemoryModel": 14, "EntryPoint": 15, "ExecutionMode": 16, "Capability": 17,
    "TypeVoid": 19, "TypeInt": 21, "TypeVector": 23, "TypeRuntimeArray": 29,
    "TypeStruct": 30, "TypePointer": 32, "TypeFunction": 33, "Constant": 43,
    "Function": 54, "FunctionEnd": 56, "Variable": 59, "Load": 61, "Store": 62,
    "AccessChain": 65, "Decorate": 71, "MemberDecorate": 72,
    "CompositeExtract": 81, "IAdd": 128, "IMul": 132, "BitwiseXor": 198,
    "Label": 248, "Return": 253,
}
OPCODE_CATALOG = {value: (f"spirv:opcode:{value}", f"Op{name}") for name, value in OP.items()}

CAP_SHADER = 1
ADDRESS_LOGICAL = 0
MEMORY_GLSL450 = 1
MODEL_GL_COMPUTE = 5
MODE_LOCAL_SIZE = 17
STORAGE_INPUT = 1
STORAGE_BUFFER = 12
DEC_BLOCK = 2
DEC_ARRAY_STRIDE = 6
DEC_BUILTIN = 11
DEC_NON_WRITABLE = 24
DEC_BINDING = 33
DEC_DESCRIPTOR_SET = 34
DEC_OFFSET = 35
BUILTIN_GLOBAL_INVOCATION_ID = 28
MAX_ID_BOUND = 65536
MAX_UAM_SSBO_BINDING = 15
TOOL_TIMEOUT_SECONDS = 60


@dataclass(frozen=True)
class TranslationResult:
    glsl: str
    binding: int
    local_size: tuple[int, int, int]
    input_binding: int | None = None


def _literal_string(words: tuple[int, ...], start: int) -> tuple[str, int]:
    data = bytearray()
    for index in range(start, len(words)):
        packed = words[index].to_bytes(4, "little")
        if 0 in packed:
            end = packed.index(0)
            if any(packed[end + 1:]):
                raise TranslationError("literal string has nonzero padding")
            data.extend(packed[:end])
            try:
                return data.decode("utf-8"), index + 1
            except UnicodeDecodeError as error:
                raise TranslationError("literal string is not UTF-8") from error
        data.extend(packed)
    raise TranslationError("literal string is not null terminated")


class _Translator:
    def __init__(self, module: Module):
        self.module = module
        self.defined: dict[int, str] = {}
        self.types: dict[int, tuple[object, ...]] = {}
        self.buffer_variables: dict[int, int] = {}
        self.constants: dict[int, tuple[int, int]] = {}
        self.constant_order: list[int] = []
        self.decorations: dict[tuple[int, int | None, int], tuple[int, ...]] = {}
        self.entry: tuple[int, tuple[int, ...]] | None = None
        self.local_size: tuple[int, int, int] | None = None
        self.function_id: int | None = None
        self.binding: int | None = None
        self.input_binding: int | None = None
        self.roles: dict[str, int] = {}
        self.body_records: list[tuple[int, tuple[int, ...]]] = []
        self.body_values: dict[int, tuple[str, tuple[int, ...]]] = {}
        self.accesses: dict[int, tuple[int, int]] = {}
        self.store: tuple[int, int] | None = None

    def fail(self, instruction: Instruction | None, message: str) -> TranslationError:
        where = "module" if instruction is None else f"byte {instruction.byte_offset}"
        return TranslationError(f"{where}: {message}")

    def ident(self, value: int, instruction: Instruction, description: str) -> int:
        if not 0 < value < self.module.id_bound:
            raise self.fail(instruction, f"{description} id {value} is outside the module bound")
        return value

    def define(self, value: int, kind: str, instruction: Instruction) -> int:
        value = self.ident(value, instruction, kind)
        if value in self.defined:
            raise self.fail(instruction, f"id {value} is defined more than once")
        self.defined[value] = kind
        return value

    def unique_role(self, role: str, value: int, instruction: Instruction) -> None:
        if role in self.roles:
            raise self.fail(instruction, f"duplicate {role} declaration")
        self.roles[role] = value

    @staticmethod
    def exact(instruction: Instruction, count: int) -> tuple[int, ...]:
        if len(instruction.operand_words) != count:
            raise TranslationError(
                f"byte {instruction.byte_offset}: {instruction.opname} requires {count} operands")
        return instruction.operand_words

    def add_decoration(self, instruction: Instruction, member: bool) -> None:
        operands = instruction.operand_words
        if member:
            if len(operands) < 3:
                raise self.fail(instruction, "OpMemberDecorate is truncated")
            target, member_index, decoration = operands[:3]
            payload = operands[3:]
            key = (self.ident(target, instruction, "decoration target"), member_index, decoration)
            expected = {DEC_OFFSET: (0,), DEC_NON_WRITABLE: ()}
            if member_index != 0 or expected.get(decoration) != payload:
                raise self.fail(instruction, "only member 0 Offset 0 and NonWritable are supported")
        else:
            if len(operands) < 2:
                raise self.fail(instruction, "OpDecorate is truncated")
            target, decoration = operands[:2]
            payload = operands[2:]
            key = (self.ident(target, instruction, "decoration target"), None, decoration)
            expected = {
                DEC_BLOCK: (), DEC_ARRAY_STRIDE: (4,),
                DEC_BUILTIN: (BUILTIN_GLOBAL_INVOCATION_ID,),
                DEC_DESCRIPTOR_SET: (0,), DEC_NON_WRITABLE: (),
            }
            if decoration == DEC_BINDING:
                if len(payload) != 1 or payload[0] > MAX_UAM_SSBO_BINDING:
                    raise self.fail(instruction, "UAM SSBO binding must be in 0..15")
            elif decoration not in expected or payload != expected[decoration]:
                raise self.fail(instruction, f"unsupported decoration {decoration} operands")
        if key in self.decorations:
            raise self.fail(instruction, "duplicate decoration")
        self.decorations[key] = tuple(payload)

    def add_type_or_global(self, instruction: Instruction) -> None:
        op = instruction.opcode
        operands = instruction.operand_words
        if op == OP["TypeVoid"]:
            (result,) = self.exact(instruction, 1)
            result = self.define(result, "type", instruction)
            self.unique_role("void_type", result, instruction)
            self.types[result] = ("void",)
        elif op == OP["TypeInt"]:
            result, width, signedness = self.exact(instruction, 3)
            if (width, signedness) != (32, 0):
                raise self.fail(instruction, "only unsigned 32-bit integers are supported")
            result = self.define(result, "type", instruction)
            self.unique_role("uint_type", result, instruction)
            self.types[result] = ("uint",)
        elif op == OP["TypeVector"]:
            result, component, count = self.exact(instruction, 3)
            if self.types.get(component) != ("uint",) or count != 3:
                raise self.fail(instruction, "only uvec3 is supported")
            result = self.define(result, "type", instruction)
            self.unique_role("uvec3_type", result, instruction)
            self.types[result] = ("vector", component, 3)
        elif op == OP["TypeRuntimeArray"]:
            result, element = self.exact(instruction, 2)
            if self.types.get(element) != ("uint",):
                raise self.fail(instruction, "storage runtime array must contain uint32")
            result = self.define(result, "type", instruction)
            self.types[result] = ("runtime_array", element)
        elif op == OP["TypeStruct"]:
            result, member = self.exact(instruction, 2)
            if self.types.get(member, (None,))[0] != "runtime_array":
                raise self.fail(instruction, "buffer struct must have exactly one runtime-array member")
            result = self.define(result, "type", instruction)
            self.types[result] = ("struct", member)
        elif op == OP["TypePointer"]:
            result, storage, pointee = self.exact(instruction, 3)
            result = self.define(result, "type", instruction)
            pointee_kind = self.types.get(pointee, (None,))[0]
            role = {(STORAGE_INPUT, "vector"): "input_pointer_type",
                    (STORAGE_BUFFER, "struct"): "buffer_pointer_type",
                    (STORAGE_BUFFER, "uint"): "element_pointer_type"}.get((storage, pointee_kind))
            if role is None:
                raise self.fail(instruction, "unsupported pointer storage class or pointee")
            if role != "buffer_pointer_type":
                self.unique_role(role, result, instruction)
            self.types[result] = ("pointer", storage, pointee)
        elif op == OP["TypeFunction"]:
            result, return_type = self.exact(instruction, 2)
            if self.types.get(return_type) != ("void",):
                raise self.fail(instruction, "entry function must be void with no parameters")
            result = self.define(result, "type", instruction)
            self.unique_role("function_type", result, instruction)
            self.types[result] = ("function", return_type)
        elif op == OP["Constant"]:
            type_id, result, literal = self.exact(instruction, 3)
            if self.types.get(type_id) != ("uint",):
                raise self.fail(instruction, "only uint32 OpConstant is supported")
            result = self.define(result, "constant", instruction)
            self.constants[result] = (type_id, literal)
            self.constant_order.append(result)
        elif op == OP["Variable"]:
            type_id, result, storage = self.exact(instruction, 3)
            result = self.define(result, "variable", instruction)
            if type_id == self.roles.get("input_pointer_type") and storage == STORAGE_INPUT:
                self.unique_role("input_variable", result, instruction)
            elif storage == STORAGE_BUFFER:
                pointer = self.types.get(type_id, ())
                if (pointer[:2] != ("pointer", STORAGE_BUFFER)
                        or self.types[pointer[2]][0] != "struct"):
                    raise self.fail(instruction, "storage buffer must point to a block struct")
                struct_id = pointer[2]
                read_only = ((result, None, DEC_NON_WRITABLE) in self.decorations
                             or (struct_id, 0, DEC_NON_WRITABLE) in self.decorations)
                role = "storage_input" if read_only else "buffer_variable"
                self.unique_role(role, result, instruction)
                self.buffer_variables[result] = type_id
            else:
                raise self.fail(instruction, "unsupported global variable")
        else:
            raise self.fail(instruction, f"unsupported global opcode {instruction.opcode}")

    def parse_body(self, instructions: tuple[Instruction, ...]) -> None:
        if not instructions or instructions[0].opcode != OP["Function"]:
            raise self.fail(None, "missing entry function")
        function = instructions[0]
        return_type, result, control, function_type = self.exact(function, 4)
        if (return_type != self.roles.get("void_type") or control != 0
                or function_type != self.roles.get("function_type")):
            raise self.fail(function, "unsupported entry function signature or controls")
        result = self.define(result, "function", function)
        self.function_id = result
        if len(instructions) < 4 or instructions[1].opcode != OP["Label"]:
            raise self.fail(function, "function must start with one basic-block label")
        (label,) = self.exact(instructions[1], 1)
        self.define(label, "label", instructions[1])

        returned = False
        ended = False
        for index, instruction in enumerate(instructions[2:], start=2):
            op = instruction.opcode
            operands = instruction.operand_words
            if ended:
                raise self.fail(instruction, "instructions after OpFunctionEnd are forbidden")
            if returned and op != OP["FunctionEnd"]:
                raise self.fail(instruction, "only OpFunctionEnd may follow OpReturn")
            if op == OP["Load"]:
                type_id, result_id, pointer = self.exact(instruction, 3)
                invocation = (type_id == self.roles.get("uvec3_type")
                              and pointer == self.roles.get("input_variable"))
                storage_word = (type_id == self.roles.get("uint_type")
                                and pointer == self.roles.get("input_element_pointer"))
                if not invocation and not storage_word:
                    raise self.fail(instruction, "load must read GlobalInvocationId or the read-only storage element")
                result_id = self.define(result_id, "value", instruction)
                if invocation:
                    self.body_values[result_id] = ("invocation_load", ())
                else:
                    self.unique_role("input_word", result_id, instruction)
                    self.body_values[result_id] = ("storage_load", (self.accesses[pointer][1],))
            elif op == OP["CompositeExtract"]:
                type_id, result_id, composite, component = self.exact(instruction, 4)
                if type_id != self.roles.get("uint_type") or component != 0:
                    raise self.fail(instruction, "only GlobalInvocationId.x extraction is supported")
                if self.body_values.get(composite, (None,))[0] != "invocation_load":
                    raise self.fail(instruction, "extract source is not the invocation-id load")
                result_id = self.define(result_id, "value", instruction)
                self.unique_role("index_value", result_id, instruction)
                self.body_values[result_id] = ("extract", (composite,))
            elif op in (OP["IAdd"], OP["IMul"], OP["BitwiseXor"]):
                type_id, result_id, left, right = self.exact(instruction, 4)
                if type_id != self.roles.get("uint_type"):
                    raise self.fail(instruction, "arithmetic result must be uint32")
                for operand in (left, right):
                    kind = self.body_values.get(operand, (None,))[0]
                    if operand not in self.constants and kind not in {"extract", "storage_load", "add", "mul", "xor"}:
                        raise self.fail(instruction, f"arithmetic operand id {operand} is not a prior uint value")
                result_id = self.define(result_id, "value", instruction)
                kind = {OP["IAdd"]: "add", OP["IMul"]: "mul", OP["BitwiseXor"]: "xor"}[op]
                self.body_values[result_id] = (kind, (left, right))
            elif op == OP["AccessChain"]:
                type_id, result_id, base, member_index, array_index = self.exact(instruction, 5)
                if type_id != self.roles.get("element_pointer_type") or base not in self.buffer_variables:
                    raise self.fail(instruction, "access chain must target a declared storage buffer")
                if self.constants.get(member_index, (None, None))[1] != 0:
                    raise self.fail(instruction, "access chain struct-member index must be constant zero")
                if array_index != self.roles.get("index_value"):
                    raise self.fail(instruction, "storage array index must be GlobalInvocationId.x")
                result_id = self.define(result_id, "pointer", instruction)
                role = "input_element_pointer" if base == self.roles.get("storage_input") else "element_pointer"
                self.unique_role(role, result_id, instruction)
                self.accesses[result_id] = (member_index, array_index)
            elif op == OP["Store"]:
                pointer, value = self.exact(instruction, 2)
                if (self.store is not None or pointer != self.roles.get("element_pointer")
                        or value not in self.body_values):
                    raise self.fail(instruction, "store must use the output access chain and a uint value")
                if self.body_values[value][0] not in {"storage_load", "add", "mul", "xor"}:
                    raise self.fail(instruction, "stored result must contain supported arithmetic or a storage load")
                self.store = (pointer, value)
            elif op == OP["Return"]:
                self.exact(instruction, 0)
                if self.store is None:
                    raise self.fail(instruction, "OpReturn must follow the storage-buffer write")
                returned = True
            elif op == OP["FunctionEnd"]:
                self.exact(instruction, 0)
                if not returned or index != len(instructions) - 1:
                    raise self.fail(instruction, "OpFunctionEnd must be final and follow OpReturn")
                ended = True
            else:
                raise self.fail(instruction, f"unsupported function opcode {instruction.opcode}")
            self.body_records.append((op, operands))
        if not ended:
            raise self.fail(function, "unterminated function")

    def validate_buffer_layout(self) -> None:
        expected_decorations = {
            (self.roles["input_variable"], None, DEC_BUILTIN): (BUILTIN_GLOBAL_INVOCATION_ID,),
        }
        used_types = set(self.buffer_variables.values())
        bindings: dict[int, int] = {}
        for variable, pointer_type in self.buffer_variables.items():
            structure = self.types[pointer_type][2]
            array_type = self.types[structure][1]
            used_types.update((structure, array_type))
            expected_decorations.update({
                (array_type, None, DEC_ARRAY_STRIDE): (4,),
                (structure, None, DEC_BLOCK): (),
                (structure, 0, DEC_OFFSET): (0,),
                (variable, None, DEC_DESCRIPTOR_SET): (0,),
            })
            binding_key = (variable, None, DEC_BINDING)
            binding_payload = self.decorations.get(binding_key)
            if binding_payload is None:
                raise self.fail(None, "storage buffer requires one Binding decoration")
            bindings[variable] = binding_payload[0]
            expected_decorations[binding_key] = binding_payload
            for key in ((variable, None, DEC_NON_WRITABLE), (structure, 0, DEC_NON_WRITABLE)):
                if key in self.decorations:
                    expected_decorations[key] = ()
        declared_types = {
            type_id for type_id, spec in self.types.items()
            if spec[0] in {"struct", "runtime_array"} or
            (spec[:2] == ("pointer", STORAGE_BUFFER) and self.types[spec[2]][0] == "struct")
        }
        if declared_types != used_types:
            raise self.fail(None, "unused storage block types are forbidden")
        if self.decorations != expected_decorations:
            raise self.fail(None, "decorations do not exactly match the supported layout")
        if len(set(bindings.values())) != len(bindings):
            raise self.fail(None, "input and output storage bindings must be distinct")
        self.binding = bindings[self.roles["buffer_variable"]]
        self.input_binding = bindings.get(self.roles.get("storage_input"))

    def validate_closed_subset(self) -> set[int]:
        required_roles = {
            "void_type", "uint_type", "uvec3_type", "input_pointer_type",
            "element_pointer_type", "function_type", "input_variable",
            "buffer_variable", "index_value", "element_pointer",
        }
        missing = sorted(required_roles - self.roles.keys())
        if missing:
            raise self.fail(None, f"missing required declarations: {', '.join(missing)}")
        if self.entry is None or self.local_size is None or self.function_id is None or self.store is None:
            raise self.fail(None, "incomplete compute entry point")
        entry_id, interfaces = self.entry
        expected_interfaces = {self.roles["input_variable"], *self.buffer_variables}
        if (entry_id != self.function_id or len(interfaces) != len(expected_interfaces)
                or set(interfaces) != expected_interfaces):
            raise self.fail(None, "entry-point interface must contain the invocation ID and all storage buffers")
        self.validate_buffer_layout()

        _, stored_value = self.store
        live: set[int] = set()

        def visit(root: int) -> None:
            pending = [root]
            while pending:
                value = pending.pop()
                if value in live:
                    continue
                live.add(value)
                record = self.body_values.get(value)
                if record is not None:
                    pending.extend(
                        operand for operand in record[1]
                        if operand in self.body_values or operand in self.constants)

        visit(stored_value)
        if self.roles["index_value"] not in live:
            raise self.fail(None, "stored expression must depend on GlobalInvocationId.x")
        if self.input_binding is not None and self.roles.get("input_word") not in live:
            raise self.fail(None, "stored expression must use the read-only storage value")
        if self.body_values.keys() - live:
            raise self.fail(None, "dead or disconnected function values are forbidden")
        member_constants = {member for member, _ in self.accesses.values()}
        allowed_constants = (live & self.constants.keys()) | member_constants
        if set(self.constants) != allowed_constants:
            raise self.fail(None, "unused constants are forbidden")
        return live

    def render(self, live: set[int]) -> TranslationResult:
        assert self.binding is not None and self.local_size is not None and self.store is not None
        x, y, z = self.local_size
        lines = [
            "#version 450", "",
            f"layout(local_size_x = {x}, local_size_y = {y}, local_size_z = {z}) in;", "",
        ]
        if self.input_binding is not None:
            lines.extend([
                f"layout(std430, binding = {self.input_binding}) readonly buffer SpirvInputBuffer {{",
                "    uint words[];", "} spirv_input;", "",
            ])
        lines.extend([
            f"layout(std430, binding = {self.binding}) buffer SpirvStorageBuffer {{",
            "    uint words[];", "} spirv_output;", "", "void main()", "{",
        ])
        for constant in self.constant_order:
            if constant in live:
                lines.append(f"    const uint v{constant} = 0x{self.constants[constant][1]:08x}u;")
        operators = {OP["IAdd"]: "+", OP["IMul"]: "*", OP["BitwiseXor"]: "^"}
        for opcode, operands in self.body_records:
            if opcode == OP["Load"]:
                _, result, pointer = operands
                if self.body_values[result][0] == "invocation_load":
                    lines.append(f"    uvec3 v{result} = gl_GlobalInvocationID;")
                else:
                    _, index = self.accesses[pointer]
                    lines.append(f"    uint v{result} = spirv_input.words[v{index}];")
            elif opcode == OP["CompositeExtract"]:
                _, result, composite, _ = operands
                lines.append(f"    uint v{result} = v{composite}.x;")
            elif opcode in operators:
                _, result, left, right = operands
                lines.append(f"    uint v{result} = v{left} {operators[opcode]} v{right};")
            elif opcode == OP["Store"]:
                _, value = operands
                lines.append(f"    spirv_output.words[v{self.roles['index_value']}] = v{value};")
        lines.extend(["}", ""])
        return TranslationResult("\n".join(lines), self.binding, self.local_size, self.input_binding)

    def translate(self) -> TranslationResult:
        if (self.module.version_major, self.module.version_minor) < (1, 4):
            raise self.fail(
                None,
                "StorageBuffer entry-point interface requires SPIR-V 1.4 or newer")
        if self.module.id_bound > MAX_ID_BOUND:
            raise self.fail(None, f"id bound exceeds {MAX_ID_BOUND}")

        phase = 0
        capabilities: list[int] = []
        memory_model: tuple[int, int] | None = None
        function_start: int | None = None
        global_ops = set(OP[name] for name in (
            "TypeVoid", "TypeInt", "TypeVector", "TypeRuntimeArray", "TypeStruct",
            "TypePointer", "TypeFunction", "Constant", "Variable"))
        for index, instruction in enumerate(self.module.instructions):
            op = instruction.opcode
            if instruction.opname is None:
                raise self.fail(instruction, f"unsupported opcode {op}")
            if op == OP["Capability"]:
                if phase > 0:
                    raise self.fail(instruction, "OpCapability is out of logical layout order")
                (capability,) = self.exact(instruction, 1)
                capabilities.append(capability)
            elif op == OP["MemoryModel"]:
                if phase > 1 or memory_model is not None:
                    raise self.fail(instruction, "duplicate or out-of-order OpMemoryModel")
                phase = 1
                memory_model = self.exact(instruction, 2)
            elif op == OP["EntryPoint"]:
                if phase > 2 or self.entry is not None:
                    raise self.fail(instruction, "duplicate or out-of-order OpEntryPoint")
                phase = 2
                operands = instruction.operand_words
                if len(operands) < 3 or operands[0] != MODEL_GL_COMPUTE:
                    raise self.fail(instruction, "exactly one GLCompute entry point is required")
                name, next_word = _literal_string(operands, 2)
                if name != "main":
                    raise self.fail(instruction, "entry point must be named main")
                self.entry = (self.ident(operands[1], instruction, "entry point"), tuple(
                    self.ident(value, instruction, "interface") for value in operands[next_word:]))
            elif op == OP["ExecutionMode"]:
                if phase > 3 or self.local_size is not None:
                    raise self.fail(instruction, "duplicate or out-of-order OpExecutionMode")
                phase = 3
                entry, mode, x, y, z = self.exact(instruction, 5)
                if self.entry is None or entry != self.entry[0] or mode != MODE_LOCAL_SIZE:
                    raise self.fail(instruction, "only LocalSize for the sole entry point is supported")
                if not 1 <= x <= 1024 or y != 1 or z != 1:
                    raise self.fail(
                        instruction,
                        "local size requires x in 1..1024 and y = z = 1")
                self.local_size = (x, y, z)
            elif op in (OP["Decorate"], OP["MemberDecorate"]):
                if phase > 4:
                    raise self.fail(instruction, "decoration is out of logical layout order")
                phase = 4
                self.add_decoration(instruction, op == OP["MemberDecorate"])
            elif op in global_ops:
                if phase > 5:
                    raise self.fail(instruction, "global declaration follows a function")
                phase = 5
                self.add_type_or_global(instruction)
            elif op == OP["Function"]:
                if phase > 5 or function_start is not None:
                    raise self.fail(instruction, "exactly one function is supported")
                phase = 6
                function_start = index
                break
            else:
                raise self.fail(instruction, f"unsupported module opcode {op}")
        if capabilities != [CAP_SHADER]:
            raise self.fail(None, "capability list must be exactly Shader")
        if memory_model != (ADDRESS_LOGICAL, MEMORY_GLSL450):
            raise self.fail(None, "memory model must be Logical GLSL450")
        if function_start is None:
            raise self.fail(None, "missing function")
        self.parse_body(self.module.instructions[function_start:])
        live = self.validate_closed_subset()
        return self.render(live)


def translate_module(module: Module) -> TranslationResult:
    """Translate an already framed module; callers still own external validation."""
    return _Translator(module).translate()


def translate_bytes(data: bytes) -> TranslationResult:
    """Frame with the existing decoder and translate the closed subset."""
    return translate_module(decode_module(data, OPCODE_CATALOG))


def _find_tool(explicit: Path | None, name: str) -> str:
    if explicit is not None:
        return str(explicit)
    found = shutil.which(name)
    if found:
        return found
    if name == "uam" and os.environ.get("DEVKITPRO"):
        candidate = Path(os.environ["DEVKITPRO"]) / "tools" / "bin" / "uam"
        for path in (candidate, candidate.with_suffix(".exe")):
            if path.is_file():
                return str(path)
    raise TranslationError(f"required tool not found: {name}")


def _run(command: list[str], description: str) -> None:
    result = subprocess.run(command, capture_output=True, text=True, errors="replace",
                            timeout=TOOL_TIMEOUT_SECONDS, check=False)
    if result.returncode:
        detail = (result.stderr or result.stdout).strip()
        raise TranslationError(f"{description} failed ({result.returncode}): {detail}")


def _atomic_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    handle, temporary = tempfile.mkstemp(prefix=path.name + ".", suffix=".tmp", dir=path.parent)
    try:
        with os.fdopen(handle, "w", encoding="utf-8", newline="\n") as stream:
            stream.write(text)
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    except BaseException:
        try:
            os.unlink(temporary)
        except FileNotFoundError:
            pass
        raise


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("module", type=Path, help="validated SPIR-V binary input")
    parser.add_argument("--glsl", type=Path, required=True, help="generated GLSL 450 output")
    parser.add_argument("--dksh", type=Path, help="optional UAM compute DKSH output")
    parser.add_argument("--spirv-val", type=Path, help="official spirv-val executable")
    parser.add_argument("--uam", type=Path, help="offline UAM executable")
    args = parser.parse_args(argv)
    try:
        destinations = [args.module.resolve(), args.glsl.resolve()]
        if args.dksh is not None:
            destinations.append(args.dksh.resolve())
        if len(set(destinations)) != len(destinations):
            raise TranslationError("input, GLSL output and DKSH output must be distinct paths")
        with args.module.open("rb") as stream:
            data = stream.read(MAX_MODULE_BYTES + 1)
        if len(data) > MAX_MODULE_BYTES:
            raise TranslationError(
                f"SPIR-V module exceeds the {MAX_MODULE_BYTES}-byte input limit")
        validator = _find_tool(args.spirv_val, "spirv-val")
        # Validate a private snapshot so the translator consumes exactly the
        # bytes accepted by spirv-val even if the input path changes meanwhile.
        with tempfile.TemporaryDirectory(prefix="skrillex-spirv-val-") as temp:
            snapshot = Path(temp) / "module.spv"
            snapshot.write_bytes(data)
            _run([validator, str(snapshot)], "SPIR-V validation")
        result = translate_bytes(data)
        if args.dksh is not None:
            uam = _find_tool(args.uam, "uam")
            args.dksh.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(prefix="skrillex-uam-", dir=args.dksh.parent) as temp:
                staged_glsl = Path(temp) / "shader.glsl"
                staged_dksh = Path(temp) / "shader.dksh"
                _atomic_text(staged_glsl, result.glsl)
                _run([uam, "-s", "comp", "-o", str(staged_dksh), str(staged_glsl)],
                     "UAM compilation")
                with staged_dksh.open("rb") as stream:
                    if stream.read(4) != b"DKSH":
                        raise TranslationError("UAM did not produce a DKSH compute shader")
                _atomic_text(args.glsl, result.glsl)
                os.replace(staged_dksh, args.dksh)
        else:
            _atomic_text(args.glsl, result.glsl)
        input_binding = "" if result.input_binding is None else f" input_binding={result.input_binding}"
        print(f"SPIR-V compute subset: binding={result.binding}{input_binding} "
              f"local_size={result.local_size} PASS")
        return 0
    except (OSError, RecursionError, subprocess.TimeoutExpired,
            SpirvFormatError, TranslationError) as error:
        print(f"SPIR-V compute translation error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
