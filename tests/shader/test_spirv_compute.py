# SPDX-License-Identifier: GPL-3.0-or-later

from __future__ import annotations

from contextlib import redirect_stderr, redirect_stdout
import io
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

from tools.isa.spirv_model import SpirvFormatError
from tools.shader import spirv_compute


def _instruction(opcode: int, *operands: int) -> list[int]:
    return [((len(operands) + 1) << 16) | opcode, *operands]


def _string_words(text: str) -> list[int]:
    data = text.encode("utf-8") + b"\0"
    data += b"\0" * (-len(data) % 4)
    return list(struct.unpack(f"<{len(data) // 4}I", data))


def fixture_module(
    *,
    constants: tuple[int, int, int] = (0x01020305, 0x2468ACE0, 0x13579BDF),
    binding: int = 0,
    descriptor_set: int = 0,
    local_size: tuple[int, int, int] = (64, 1, 1),
    arithmetic_add_opcode: int = 128,
    extract_component: int = 0,
    signedness: int = 0,
    include_block: bool = True,
    dead_value: bool = False,
    expression_uses_index: bool = True,
    second_function: bool = False,
    version: tuple[int, int] = (1, 5),
    input_binding: int | None = None,
    input_read_only: str = "member",
    input_index: int = 19,
    input_value_used: bool = True,
    store_to_input: bool = False,
    copy_input: bool = False,
) -> bytes:
    # IDs intentionally mirror the human-readable fixture.
    version_word = (version[0] << 16) | (version[1] << 8)
    bound = 26 if second_function else 25 if dead_value else 24
    interfaces = [2, 3]
    if input_binding is not None:
        bound = 31
        interfaces.append(26)
    words = [0x07230203, version_word, 0, bound, 0]
    words += _instruction(17, 1)  # Shader
    words += _instruction(14, 0, 1)  # Logical GLSL450
    words += _instruction(15, 5, 1, *_string_words("main"), *interfaces)
    words += _instruction(16, 1, 17, *local_size)
    words += _instruction(71, 2, 11, 28)
    words += _instruction(71, 7, 6, 4)
    words += _instruction(72, 8, 0, 35, 0)
    if include_block:
        words += _instruction(71, 8, 2)
    words += _instruction(71, 3, 34, descriptor_set)
    words += _instruction(71, 3, 33, binding)
    if input_binding is not None:
        words += _instruction(71, 26, 34, 0)
        words += _instruction(71, 26, 33, input_binding)
        if input_read_only == "member":
            words += _instruction(71, 27, 2)
            words += _instruction(72, 27, 0, 35, 0)
            words += _instruction(72, 27, 0, 24)
        if input_read_only == "variable":
            words += _instruction(71, 26, 24)
    words += _instruction(19, 4)
    words += _instruction(21, 5, 32, signedness)
    words += _instruction(23, 6, 5, 3)
    words += _instruction(29, 7, 5)
    words += _instruction(30, 8, 7)
    words += _instruction(32, 9, 1, 6)
    words += _instruction(32, 10, 12, 8)
    words += _instruction(32, 11, 12, 5)
    if input_binding is not None and input_read_only == "member":
        words += _instruction(30, 27, 7)
        words += _instruction(32, 28, 12, 27)
    words += _instruction(33, 12, 4)
    words += _instruction(43, 5, 13, 0)
    if not copy_input:
        for result, constant in enumerate(constants, start=14):
            words += _instruction(43, 5, result, constant)
    words += _instruction(59, 9, 2, 1)
    words += _instruction(59, 10, 3, 12)
    if input_binding is not None:
        words += _instruction(59, 28 if input_read_only == "member" else 10, 26, 12)
    words += _instruction(54, 4, 1, 0, 12)
    words += _instruction(248, 17)
    words += _instruction(61, 6, 18, 2)
    words += _instruction(81, 5, 19, 18, extract_component)
    left = 19 if expression_uses_index else 14
    if input_binding is not None:
        words += _instruction(65, 11, 29, 26, 13, input_index)
        words += _instruction(61, 5, 30, 29)
        if input_value_used:
            left = 30
    if not copy_input:
        words += _instruction(132, 5, 20, left, 14)
        words += _instruction(arithmetic_add_opcode, 5, 21, 20, 15)
        words += _instruction(198, 5, 22, 21, 16)
    if dead_value:
        words += _instruction(128, 5, 24, 19, 14)
    words += _instruction(65, 11, 23, 3, 13, 19)
    words += _instruction(62, 29 if store_to_input else 23, 30 if copy_input else 22)
    words += _instruction(253)
    words += _instruction(56)
    if second_function:
        words += _instruction(54, 4, 24, 0, 12)
        words += _instruction(248, 25)
        words += _instruction(253)
        words += _instruction(56)
    return struct.pack(f"<{len(words)}I", *words)


class SpirvComputeTranslationTests(unittest.TestCase):
    def test_exact_kernel_is_translated_from_operands(self) -> None:
        result = spirv_compute.translate_bytes(fixture_module())
        self.assertEqual(result.binding, 0)
        self.assertIsNone(result.input_binding)
        self.assertEqual(result.local_size, (64, 1, 1))
        self.assertIn("#version 450", result.glsl)
        self.assertIn("const uint v14 = 0x01020305u;", result.glsl)
        self.assertIn("uint v20 = v19 * v14;", result.glsl)
        self.assertIn("uint v21 = v20 + v15;", result.glsl)
        self.assertIn("uint v22 = v21 ^ v16;", result.glsl)
        self.assertIn("spirv_output.words[v19] = v22;", result.glsl)
        self.assertNotIn("v13 =", result.glsl)  # structural zero is not emitted

    def test_constants_binding_and_local_size_are_not_canned(self) -> None:
        result = spirv_compute.translate_bytes(fixture_module(
            constants=(7, 11, 13), binding=5, local_size=(8, 1, 1)))
        self.assertEqual(result.binding, 5)
        self.assertEqual(result.local_size, (8, 1, 1))
        self.assertIn("binding = 5", result.glsl)
        self.assertIn("local_size_x = 8, local_size_y = 1", result.glsl)
        self.assertIn("0x00000007u", result.glsl)
        self.assertIn("0x0000000bu", result.glsl)
        self.assertIn("0x0000000du", result.glsl)

    def test_reads_storage_input_and_uses_its_value_in_the_store(self) -> None:
        result = spirv_compute.translate_bytes(fixture_module(input_binding=1))
        self.assertEqual((result.binding, result.input_binding), (0, 1))
        self.assertIn("binding = 1) readonly buffer SpirvInputBuffer", result.glsl)
        self.assertIn("uint v30 = spirv_input.words[v19];", result.glsl)
        self.assertIn("uint v20 = v30 * v14;", result.glsl)
        self.assertIn("spirv_output.words[v19] = v22;", result.glsl)

    def test_can_copy_when_nonwritable_is_on_the_variable(self) -> None:
        result = spirv_compute.translate_bytes(fixture_module(
            binding=5, input_binding=15, input_read_only="variable", copy_input=True))
        self.assertEqual((result.binding, result.input_binding), (5, 15))
        self.assertIn("spirv_output.words[v19] = v30;", result.glsl)
        self.assertNotIn("const uint", result.glsl)

    def test_rejects_repeated_storage_bindings(self) -> None:
        self.assert_rejected("bindings must be distinct", input_binding=0)

    def test_two_buffer_path_requires_nonwritable_input(self) -> None:
        self.assert_rejected("duplicate buffer_variable", input_binding=1, input_read_only="none")

    def test_storage_input_requires_matching_invocation_index(self) -> None:
        self.assert_rejected("storage array index must be GlobalInvocationId.x", input_binding=1, input_index=14)

    def test_store_to_read_only_binding_is_rejected(self) -> None:
        self.assert_rejected("store must use the output access chain", input_binding=1, store_to_input=True)

    def test_input_load_must_contribute_to_the_result(self) -> None:
        self.assert_rejected("must use the read-only storage value", input_binding=1, input_value_used=False)

    def assert_rejected(self, message: str, **kwargs: object) -> None:
        with self.assertRaisesRegex(spirv_compute.TranslationError, message):
            spirv_compute.translate_bytes(fixture_module(**kwargs))

    def test_unsupported_arithmetic_opcode_is_rejected(self) -> None:
        self.assert_rejected("unsupported function opcode 130", arithmetic_add_opcode=130)

    def test_nonzero_descriptor_set_is_rejected(self) -> None:
        self.assert_rejected("unsupported decoration", descriptor_set=1)

    def test_out_of_range_uam_binding_is_rejected(self) -> None:
        self.assert_rejected("binding must be in 0..15", binding=16)

    def test_excessive_local_size_x_is_rejected(self) -> None:
        self.assert_rejected("x in 1..1024", local_size=(1025, 1, 1))

    def test_local_size_y_or_z_greater_than_one_is_rejected(self) -> None:
        self.assert_rejected("y = z = 1", local_size=(8, 2, 1))

    def test_spirv_13_storage_buffer_interface_is_rejected(self) -> None:
        self.assert_rejected("requires SPIR-V 1.4", version=(1, 3))

    def test_wrong_builtin_component_is_rejected(self) -> None:
        self.assert_rejected("GlobalInvocationId.x", extract_component=1)

    def test_signed_integer_is_rejected(self) -> None:
        self.assert_rejected("unsigned 32-bit", signedness=1)

    def test_missing_block_layout_is_rejected(self) -> None:
        self.assert_rejected("decorations do not exactly", include_block=False)

    def test_dead_value_is_rejected(self) -> None:
        self.assert_rejected("dead or disconnected", dead_value=True)

    def test_expression_must_depend_on_invocation_id(self) -> None:
        self.assert_rejected("must depend", expression_uses_index=False)

    def test_second_function_is_rejected(self) -> None:
        self.assert_rejected("OpFunctionEnd must be final", second_function=True)

    def test_invalid_framing_uses_existing_decoder(self) -> None:
        with self.assertRaises(SpirvFormatError):
            spirv_compute.translate_bytes(b"not spirv")

    def test_cli_validator_failure_creates_no_output(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            module = root / "input.spv"
            output = root / "output.glsl"
            module.write_bytes(fixture_module())
            with mock.patch.object(
                    spirv_compute, "_run",
                    side_effect=spirv_compute.TranslationError("validator refused fixture")), \
                    redirect_stderr(io.StringIO()):
                status = spirv_compute.main(
                    [str(module), "--glsl", str(output), "--spirv-val", "spirv-val"])
            self.assertEqual(status, 1)
            self.assertFalse(output.exists())

    def test_cli_validates_the_exact_bounded_snapshot(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            module = root / "input.spv"
            output = root / "output.glsl"
            source = fixture_module()
            module.write_bytes(source)
            validated: list[bytes] = []

            def record_snapshot(command: list[str], _description: str) -> None:
                validated.append(Path(command[1]).read_bytes())

            with mock.patch.object(spirv_compute, "_run") as runner:
                runner.side_effect = record_snapshot
                with redirect_stdout(io.StringIO()):
                    status = spirv_compute.main(
                        [str(module), "--glsl", str(output), "--spirv-val", "spirv-val"])
            self.assertEqual(status, 0)
            runner.assert_called_once()
            self.assertEqual(validated, [source])
            self.assertIn("spirv_output.words", output.read_text(encoding="utf-8"))

    def test_cli_oversized_input_is_rejected_before_external_tools(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            module = root / "too-large.spv"
            output = root / "output.glsl"
            module.write_bytes(b"\0" * (spirv_compute.MAX_MODULE_BYTES + 1))
            with mock.patch.object(spirv_compute, "_run") as runner, \
                    redirect_stderr(io.StringIO()):
                status = spirv_compute.main(
                    [str(module), "--glsl", str(output), "--spirv-val", "spirv-val"])
            self.assertEqual(status, 1)
            runner.assert_not_called()
            self.assertFalse(output.exists())

    def test_cli_uam_failure_does_not_publish_partial_outputs(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            module = root / "input.spv"
            glsl = root / "output.glsl"
            dksh = root / "output.dksh"
            module.write_bytes(fixture_module())
            glsl.write_text("old glsl", encoding="utf-8")
            dksh.write_bytes(b"old dksh")
            failure = spirv_compute.TranslationError("UAM refused generated GLSL")
            with mock.patch.object(spirv_compute, "_run", side_effect=[None, failure]), \
                    redirect_stderr(io.StringIO()):
                status = spirv_compute.main([
                    str(module), "--glsl", str(glsl), "--dksh", str(dksh),
                    "--spirv-val", "spirv-val", "--uam", "uam"])
            self.assertEqual(status, 1)
            self.assertEqual(glsl.read_text(encoding="utf-8"), "old glsl")
            self.assertEqual(dksh.read_bytes(), b"old dksh")

    def test_cli_invokes_uam_compute_and_publishes_both_outputs(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            module = root / "input.spv"
            glsl = root / "output.glsl"
            dksh = root / "output.dksh"
            module.write_bytes(fixture_module())
            commands: list[list[str]] = []

            def emulate_tools(command: list[str], _description: str) -> None:
                commands.append(command)
                if "-o" in command:
                    Path(command[command.index("-o") + 1]).write_bytes(b"DKSH")

            with mock.patch.object(spirv_compute, "_run", side_effect=emulate_tools), \
                    redirect_stdout(io.StringIO()):
                status = spirv_compute.main([
                    str(module), "--glsl", str(glsl), "--dksh", str(dksh),
                    "--spirv-val", "spirv-val", "--uam", "uam"])
            self.assertEqual(status, 0)
            self.assertEqual(commands[1][1:3], ["-s", "comp"])
            self.assertIn("spirv_output.words", glsl.read_text(encoding="utf-8"))
            self.assertEqual(dksh.read_bytes(), b"DKSH")

    def test_cli_rejects_successful_uam_without_dksh_before_publishing(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            module = root / "input.spv"
            glsl = root / "output.glsl"
            dksh = root / "output.dksh"
            module.write_bytes(fixture_module())
            glsl.write_text("old glsl", encoding="utf-8")
            dksh.write_bytes(b"old dksh")

            def no_shader_output(command: list[str], _description: str) -> None:
                if "-o" in command:
                    Path(command[command.index("-o") + 1]).write_bytes(b"not DKSH")

            with mock.patch.object(spirv_compute, "_run", side_effect=no_shader_output), \
                    redirect_stderr(io.StringIO()):
                status = spirv_compute.main([
                    str(module), "--glsl", str(glsl), "--dksh", str(dksh),
                    "--spirv-val", "spirv-val", "--uam", "uam"])
            self.assertEqual(status, 1)
            self.assertEqual(glsl.read_text(encoding="utf-8"), "old glsl")
            self.assertEqual(dksh.read_bytes(), b"old dksh")


    @unittest.skipUnless(hasattr(os, "mkfifo") and hasattr(os, "O_NONBLOCK"),
                         "requires POSIX FIFO support")
    def test_cli_refuses_fifo_before_validation_and_after_path_race(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            module = root / "input.spv"
            output = root / "output.glsl"
            output.write_text("old glsl", encoding="utf-8")
            os.mkfifo(module)
            argv = [str(module), "--glsl", str(output), "--spirv-val", "spirv-val"]
            # A broken reader can block indefinitely on a FIFO with no writer.
            # Bound both the direct and simulated path-race regression externally.
            probe = """
from contextlib import nullcontext
from pathlib import Path
import sys
from unittest import mock
from tools.shader import spirv_compute
race = sys.argv[1] == "race"
patch = mock.patch.object(Path, "is_file", return_value=True) if race else nullcontext()
with patch, mock.patch.object(spirv_compute, "_run") as runner:
    status = spirv_compute.main(sys.argv[2:])
    runner.assert_not_called()
raise SystemExit(status)
"""
            for variant in ("direct", "race"):
                with self.subTest(variant=variant):
                    result = subprocess.run(
                        [sys.executable, "-c", probe, variant, *argv],
                        cwd=Path(__file__).resolve().parents[2],
                        capture_output=True, text=True, timeout=10, check=False)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertIn("regular file", result.stderr)
                    self.assertNotIn("Traceback", result.stderr)
                    self.assertEqual(result.stdout, "")
                    self.assertEqual(output.read_text(encoding="utf-8"), "old glsl")
            module.unlink()
            module.write_bytes(fixture_module())
            with mock.patch.object(spirv_compute, "_run") as runner, \
                    redirect_stdout(io.StringIO()):
                self.assertEqual(spirv_compute.main(argv), 0)
            runner.assert_called_once()
            self.assertIn("spirv_output.words", output.read_text(encoding="utf-8"))

    def test_cli_refuses_directory_before_validation(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            output = root / "output.glsl"
            with mock.patch.object(spirv_compute, "_run") as runner, \
                    redirect_stderr(io.StringIO()) as errors:
                status = spirv_compute.main(
                    [str(root), "--glsl", str(output), "--spirv-val", "spirv-val"])
            self.assertEqual(status, 1)
            self.assertIn("regular file", errors.getvalue())
            runner.assert_not_called()
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
