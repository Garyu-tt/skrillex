# SPDX-License-Identifier: GPL-3.0-or-later
from contextlib import redirect_stdout, redirect_stderr
from dataclasses import asdict
import io
import json
import tracemalloc
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from tools.isa.spirv_decode import (MAGIC, MAX_CATALOG_BYTES, MAX_MODULE_BYTES,
                                     _encode_module, _read_input, catalog_opcodes, decode_module, main)
from tools.isa.spirv_model import SpirvFormatError


def module(*instructions, prefix="<", version=0x00010600, bound=3, schema=0):
    words = (MAGIC, version, 71, bound, schema) + instructions
    return struct.pack(prefix + "I" * len(words), *words)


def python_command(*args):
    return [sys.executable, "-E", *(["-O"] * sys.flags.optimize), "-B", *args]


class SpirvDecodeTests(unittest.TestCase):
    def test_initial_descriptor_fault_with_cleanup_failure(self):
        import stat
        from types import SimpleNamespace
        for kind in ("catalog", "module"):
            for mode in ("snapshot", "identity", "nonregular", "size", "mtime", "ctime"):
                with self.subTest(kind=kind, mode=mode), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fstat, close = os.fstat, os.close
                    primary = OSError("injected initial descriptor snapshot failure")
                    observed, closed = [], []

                    def fail_snapshot(fd):
                        observed.append(fd)
                        if mode == "snapshot":
                            raise primary
                        snapshot = fstat(fd)
                        fields = {field: getattr(snapshot, field) for field in
                                  ('st_mode', 'st_dev', 'st_ino', 'st_size', 'st_mtime_ns', 'st_ctime_ns')}
                        if mode == 'nonregular':
                            fields['st_mode'] = stat.S_IFDIR
                        else:
                            field = {'identity': 'st_ino', 'size': 'st_size',
                                     'mtime': 'st_mtime_ns', 'ctime': 'st_ctime_ns'}[mode]
                            fields[field] += 1
                        return SimpleNamespace(**fields)

                    def fail_close(fd):
                        closed.append(fd)
                        close(fd)
                        raise OSError("injected descriptor cleanup failure")

                    expected = ("injected initial descriptor snapshot failure" if mode == "snapshot"
                                else f"SPIR-V {kind} must be a regular file" if mode == "nonregular"
                                else f"SPIR-V {kind} changed before reading")
                    with patch.object(os, "fstat", side_effect=fail_snapshot), \
                            patch.object(os, "close", side_effect=fail_close), \
                            patch.object(os, "fdopen") as stream:
                        with self.assertRaisesRegex(SpirvFormatError,
                                expected + "; descriptor cleanup failed: injected descriptor cleanup failure") as error:
                            _read_input(path, len(original), kind)
                        stream.assert_not_called()
                    if mode == "snapshot":
                        self.assertIs(error.exception.__cause__, primary)
                    else:
                        self.assertIsInstance(error.exception.__cause__, SpirvFormatError)
                        self.assertEqual(str(error.exception.__cause__), expected)
                    self.assertEqual(len(observed), 1)
                    self.assertEqual(closed, observed)
                    with self.assertRaises(OSError):
                        os.fstat(observed[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)

    def test_stream_entry_failure_releases_descriptor(self):
        for kind in ("catalog", "module"):
            for descriptor_failure in (False, True):
                with self.subTest(kind=kind, descriptor_failure=descriptor_failure), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fdopen, close = os.fdopen, os.close
                    primary = OSError("injected stream entry failure")
                    events, acquired = [], []

                    class FailedEntry:
                        def __init__(self, fd, *args, **kwargs):
                            self.stream = fdopen(fd, *args, **kwargs)
                            acquired.append(fd)
                            events.append(("open", kwargs.get("closefd")))

                        def __enter__(self):
                            self.stream.close()
                            events.append(("enter", self.stream.closed))
                            raise primary

                        def read(self, count):
                            events.append(("read", count))
                            raise AssertionError("read after failed entry")

                        def __exit__(self, *args):
                            events.append(("exit",))
                            raise AssertionError("exit after failed entry")

                    def close_descriptor(fd):
                        events.append(("close", fd))
                        close(fd)
                        if descriptor_failure:
                            raise OSError("injected descriptor cleanup failure")

                    with patch.object(os, "fdopen", side_effect=FailedEntry), \
                            patch.object(os, "close", side_effect=close_descriptor):
                        expected = SpirvFormatError if descriptor_failure else OSError
                        with self.assertRaises(expected) as error:
                            _read_input(path, len(original), kind)
                    if descriptor_failure:
                        self.assertIs(error.exception.__cause__, primary)
                        self.assertIn("descriptor cleanup failed: injected descriptor cleanup failure", str(error.exception))
                    else:
                        self.assertIs(error.exception, primary)
                    self.assertNotIn("stream cleanup failed", str(error.exception))
                    self.assertEqual(len(acquired), 1)
                    self.assertEqual(events, [("open", False), ("enter", True), ("close", acquired[0])])
                    with self.assertRaises(OSError):
                        os.fstat(acquired[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)

    def test_input_reader_preserves_primary_and_cleanup_errors(self):
        for kind in ("catalog", "module"):
            for mode in ("read", "close", "both"):
                with self.subTest(kind=kind, mode=mode), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    close = os.close
                    descriptors = []

                    def fail_close(fd):
                        descriptors.append(fd)
                        close(fd)
                        if mode != "read":
                            raise OSError("injected descriptor cleanup failure")

                    with patch.object(os, "close", side_effect=fail_close):
                        if mode == "close":
                            with self.assertRaisesRegex(OSError, "injected descriptor cleanup failure"):
                                _read_input(path, len(original), kind)
                        else:
                            with patch.object(os, "fdopen", side_effect=OSError("injected stream acquisition failure")):
                                if mode == "both":
                                    with self.assertRaisesRegex(
                                            SpirvFormatError,
                                            "injected stream acquisition failure.*injected descriptor cleanup failure") as error:
                                        _read_input(path, len(original), kind)
                                    self.assertIsInstance(error.exception.__cause__, OSError)
                                else:
                                    with self.assertRaisesRegex(OSError, "injected stream acquisition failure"):
                                        _read_input(path, len(original), kind)
                    self.assertEqual(len(descriptors), 1)
                    with self.assertRaises(OSError):
                        os.fstat(descriptors[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)

    def test_input_reader_preserves_read_or_short_read_with_cleanup_failure(self):
        for kind in ("catalog", "module"):
            for mode in ("error", "short"):
                with self.subTest(kind=kind, mode=mode), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fdopen, close = os.fdopen, os.close
                    acquired, closed, requests = [], [], []
                    primary = OSError("injected read failure")

                    class InterruptedRead:
                        def __init__(self, fd, *args, **kwargs):
                            acquired.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)

                        def __enter__(self):
                            return self

                        def __exit__(self, *args):
                            self.stream.close()

                        def read(self, count):
                            requests.append(count)
                            if mode == "error":
                                raise primary
                            return self.stream.read(len(original) - 1)

                    def fail_close(fd):
                        closed.append(fd)
                        close(fd)
                        raise OSError("injected descriptor cleanup failure")

                    reason = ("injected read failure" if mode == "error" else
                              "changed or was incompletely read")
                    with patch.object(os, "fdopen", side_effect=InterruptedRead), \
                            patch.object(os, "close", side_effect=fail_close):
                        with self.assertRaisesRegex(
                                SpirvFormatError, reason + ".*descriptor cleanup failed: injected descriptor cleanup failure") as error:
                            _read_input(path, len(original), kind)
                    if mode == "error":
                        self.assertIs(error.exception.__cause__, primary)
                    else:
                        self.assertIsInstance(error.exception.__cause__, SpirvFormatError)
                        self.assertIn(reason, str(error.exception.__cause__))
                    self.assertEqual(requests, [len(original) + 1])
                    self.assertEqual(len(acquired), 1)
                    self.assertEqual(closed, acquired)
                    with self.assertRaises(OSError):
                        os.fstat(acquired[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)

    def test_simultaneous_read_stream_and_descriptor_failures(self):
        for kind in ("catalog", "module"):
            for descriptor_failure in (False, True):
                with self.subTest(kind=kind, descriptor_failure=descriptor_failure), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fdopen, close = os.fdopen, os.close
                    primary = OSError("injected read failure")
                    acquired, closed, exited = [], [], []

                    class FailingReadAndExit:
                        def __init__(self, fd, *args, **kwargs):
                            acquired.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)

                        def __enter__(self):
                            return self

                        def read(self, count):
                            raise primary

                        def __exit__(self, exc_type, exc, tb):
                            exited.append(exc)
                            self.stream.close()
                            raise OSError("injected stream cleanup failure")

                    def close_descriptor(fd):
                        closed.append(fd)
                        close(fd)
                        if descriptor_failure:
                            raise OSError("injected descriptor cleanup failure")

                    with patch.object(os, "fdopen", side_effect=FailingReadAndExit), \
                            patch.object(os, "close", side_effect=close_descriptor):
                        with self.assertRaises(SpirvFormatError) as error:
                            _read_input(path, len(original), kind)
                    self.assertIn("injected read failure", str(error.exception))
                    self.assertIn("stream cleanup failed: injected stream cleanup failure", str(error.exception))
                    combined = error.exception
                    if descriptor_failure:
                        self.assertIn("descriptor cleanup failed: injected descriptor cleanup failure", str(combined))
                        combined = combined.__cause__
                        self.assertIsInstance(combined, SpirvFormatError)
                    self.assertIs(combined.__cause__, primary)
                    self.assertEqual(exited, [primary])
                    self.assertEqual(len(acquired), 1)
                    self.assertEqual(closed, acquired)
                    with self.assertRaises(OSError):
                        os.fstat(acquired[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)

    def test_size_refusal_survives_stream_cleanup(self):
        for kind in ("catalog", "module"):
            for mode in ("short", "oversized"):
                for descriptor_failure in (False, True):
                    with self.subTest(kind=kind, mode=mode, descriptor_failure=descriptor_failure), TemporaryDirectory() as work:
                        path = Path(work) / kind
                        original = b"abcd"
                        path.write_bytes(original)
                        fdopen, close = os.fdopen, os.close
                        acquired, closed, exited, requests = [], [], [], []

                        class BadSizeAndExit:
                            def __init__(self, fd, *args, **kwargs):
                                acquired.append(fd)
                                self.stream = fdopen(fd, *args, **kwargs)

                            def __enter__(self):
                                return self

                            def read(self, count):
                                requests.append(count)
                                if mode == "short":
                                    return self.stream.read(count - 2)
                                with path.open("ab") as writer:
                                    writer.write(b"e")
                                return self.stream.read(count)

                            def __exit__(self, exc_type, exc, tb):
                                exited.append(exc)
                                self.stream.close()
                                raise OSError("injected stream cleanup failure")

                        def close_descriptor(fd):
                            closed.append(fd)
                            close(fd)
                            if descriptor_failure:
                                raise OSError("injected descriptor cleanup failure")

                        with patch.object(os, "fdopen", side_effect=BadSizeAndExit), patch.object(os, "close", side_effect=close_descriptor):
                            with self.assertRaises(SpirvFormatError) as error:
                                _read_input(path, len(original), kind)
                        combined = error.exception
                        if descriptor_failure:
                            self.assertIn("descriptor cleanup failed: injected descriptor cleanup failure", str(combined))
                            combined = combined.__cause__
                        self.assertIsInstance(combined, SpirvFormatError)
                        self.assertIn("stream cleanup failed: injected stream cleanup failure", str(combined))
                        self.assertIsInstance(combined.__cause__, SpirvFormatError)
                        self.assertEqual(exited, [combined.__cause__])
                        message = "changed or was incompletely read" if mode == "short" else "exceeds the decoder byte limit"
                        self.assertEqual(str(combined.__cause__), f"SPIR-V {kind} {message}")
                        self.assertEqual(requests, [len(original) + 1])
                        self.assertEqual(len(acquired), 1)
                        self.assertEqual(closed, acquired)
                        with self.assertRaises(OSError):
                            os.fstat(acquired[0])
                        self.assertEqual(path.read_bytes(), original if mode == "short" else original + b"e")
                        path.write_bytes(original)
                        self.assertEqual(_read_input(path, len(original), kind), original)

    def test_read_error_propagation_is_not_stream_cleanup_failure(self):
        for kind in ("catalog", "module"):
            for reraise in (False, True):
                for descriptor_failure in (False, True):
                    with self.subTest(kind=kind, reraise=reraise, descriptor_failure=descriptor_failure), TemporaryDirectory() as work:
                        path = Path(work) / kind
                        original = b"abcd"
                        path.write_bytes(original)
                        fdopen, close = os.fdopen, os.close
                        primary = OSError("injected read failure")
                        events, acquired = [], []

                        class ReadFailure:
                            def __init__(self, fd, *args, **kwargs):
                                self.stream = fdopen(fd, *args, **kwargs)
                                acquired.append(fd)
                                events.append(("open", kwargs.get("closefd")))

                            def __enter__(self):
                                return self

                            def read(self, count):
                                events.append(("read", count))
                                raise primary

                            def __exit__(self, exc_type, exc, tb):
                                self.stream.close()
                                events.append(("exit", exc, self.stream.closed))
                                if reraise:
                                    raise exc
                                return False

                        def close_descriptor(fd):
                            events.append(("close", fd))
                            close(fd)
                            if descriptor_failure:
                                raise OSError("injected descriptor cleanup failure")

                        with patch.object(os, "fdopen", side_effect=ReadFailure), \
                                patch.object(os, "close", side_effect=close_descriptor):
                            expected = SpirvFormatError if descriptor_failure else OSError
                            with self.assertRaises(expected) as error:
                                _read_input(path, len(original), kind)
                        if descriptor_failure:
                            self.assertIs(error.exception.__cause__, primary)
                            self.assertIn("descriptor cleanup failed: injected descriptor cleanup failure", str(error.exception))
                        else:
                            self.assertIs(error.exception, primary)
                        self.assertNotIn("stream cleanup failed", str(error.exception))
                        self.assertEqual(len(acquired), 1)
                        self.assertEqual(events, [("open", False), ("read", len(original) + 1),
                                                  ("exit", primary, True), ("close", acquired[0])])
                        with self.assertRaises(OSError):
                            os.fstat(acquired[0])
                        self.assertEqual(path.read_bytes(), original)
                        self.assertEqual(_read_input(path, len(original), kind), original)

    def test_distinct_read_and_cleanup_errors_with_identical_messages(self):
        for kind in ("catalog", "module"):
            for descriptor_failure in (False, True):
                with self.subTest(kind=kind, descriptor_failure=descriptor_failure), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fdopen, close = os.fdopen, os.close
                    primary = OSError("injected read failure")
                    acquired, closed, exited = [], [], []

                    class FailingReadAndExit:
                        def __init__(self, fd, *args, **kwargs):
                            acquired.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)

                        def __enter__(self):
                            return self

                        def read(self, count):
                            raise primary

                        def __exit__(self, exc_type, exc, tb):
                            exited.append(exc)
                            self.stream.close()
                            raise OSError(str(exc))

                    def close_descriptor(fd):
                        closed.append(fd)
                        close(fd)
                        if descriptor_failure:
                            raise OSError("injected descriptor cleanup failure")

                    with patch.object(os, "fdopen", side_effect=FailingReadAndExit), \
                            patch.object(os, "close", side_effect=close_descriptor):
                        with self.assertRaises(SpirvFormatError) as error:
                            _read_input(path, len(original), kind)
                    self.assertIn("injected read failure", str(error.exception))
                    self.assertIn("stream cleanup failed: injected read failure", str(error.exception))
                    combined = error.exception
                    if descriptor_failure:
                        self.assertIn("descriptor cleanup failed: injected descriptor cleanup failure", str(combined))
                        combined = combined.__cause__
                        self.assertIsInstance(combined, SpirvFormatError)
                    self.assertIs(combined.__cause__, primary)
                    self.assertEqual(exited, [primary])
                    self.assertEqual(len(acquired), 1)
                    self.assertEqual(closed, acquired)
                    with self.assertRaises(OSError):
                        os.fstat(acquired[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)

    def test_input_reader_preserves_stream_exit_failure_and_releases_descriptor(self):
        for kind in ("catalog", "module"):
            for combined in (False, True):
                with self.subTest(kind=kind, combined=combined), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fdopen, close = os.fdopen, os.close
                    primary = OSError("injected stream exit failure")
                    acquired, closed, requests, exited = [], [], [], []

                    class FailingExit:
                        def __init__(self, fd, *args, **kwargs):
                            acquired.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)

                        def __enter__(self):
                            return self

                        def read(self, count):
                            requests.append(count)
                            return self.stream.read(count)

                        def __exit__(self, exc_type, exc, tb):
                            exited.append(exc_type)
                            self.stream.close()
                            raise primary

                    def close_descriptor(fd):
                        closed.append(fd)
                        close(fd)
                        if combined:
                            raise OSError("injected descriptor cleanup failure")

                    with patch.object(os, "fdopen", side_effect=FailingExit), \
                            patch.object(os, "close", side_effect=close_descriptor):
                        if combined:
                            with self.assertRaisesRegex(SpirvFormatError,
                                    "injected stream exit failure.*descriptor cleanup failed: injected descriptor cleanup failure") as error:
                                _read_input(path, len(original), kind)
                            self.assertIs(error.exception.__cause__, primary)
                        else:
                            with self.assertRaises(OSError) as error:
                                _read_input(path, len(original), kind)
                            self.assertIs(error.exception, primary)
                    self.assertEqual(exited, [None])
                    self.assertEqual(requests, [len(original) + 1])
                    self.assertEqual(len(acquired), 1)
                    self.assertEqual(closed, acquired)
                    with self.assertRaises(OSError):
                        os.fstat(acquired[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)

    def test_input_reader_preserves_final_snapshot_and_cleanup_errors(self):
        for kind in ("catalog", "module"):
            for stage in ("descriptor", "pathname"):
                for combined in (False, True):
                    with self.subTest(kind=kind, stage=stage, combined=combined), TemporaryDirectory() as work:
                        path = Path(work) / kind
                        original = b"abcd"
                        path.write_bytes(original)
                        fstat, path_stat, close = os.fstat, Path.stat, os.close
                        primary = OSError("injected final snapshot failure")
                        descriptors, paths, closed = [], [], []

                        def snapshot_descriptor(fd):
                            descriptors.append(fd)
                            if stage == "descriptor" and len(descriptors) == 2:
                                raise primary
                            return fstat(fd)

                        def snapshot_path(target, *args, **kwargs):
                            if target == path:
                                paths.append(target)
                                if stage == "pathname" and len(paths) == 2:
                                    raise primary
                            return path_stat(target, *args, **kwargs)

                        def close_descriptor(fd):
                            closed.append(fd)
                            close(fd)
                            if combined:
                                raise OSError("injected descriptor cleanup failure")

                        with patch.object(os, "fstat", side_effect=snapshot_descriptor), \
                                patch.object(Path, "stat", snapshot_path), \
                                patch.object(os, "close", side_effect=close_descriptor):
                            if combined:
                                with self.assertRaisesRegex(SpirvFormatError,
                                        "injected final snapshot failure.*descriptor cleanup failed: injected descriptor cleanup failure") as error:
                                    _read_input(path, len(original), kind)
                                self.assertIs(error.exception.__cause__, primary)
                            else:
                                with self.assertRaises(OSError) as error:
                                    _read_input(path, len(original), kind)
                                self.assertIs(error.exception, primary)
                        self.assertEqual(len(descriptors), 2)
                        self.assertEqual(descriptors[0], descriptors[1])
                        self.assertEqual(len(paths), 1 if stage == "descriptor" else 2)
                        self.assertEqual(closed, descriptors[:1])
                        with self.assertRaises(OSError):
                            os.fstat(closed[0])
                        self.assertEqual(path.read_bytes(), original)
                        self.assertEqual(_read_input(path, len(original), kind), original)

    def test_cli_python_optimization_matches_parent(self):
        for level in ("0", "3"):
            with self.subTest(environment_optimize=level):
                result = subprocess.run(
                    python_command("-c", "import sys; print(sys.flags.optimize, sys.dont_write_bytecode)"),
                    env={**os.environ, "PYTHONOPTIMIZE": level},
                    capture_output=True, text=True, check=True, timeout=10,
                )
                self.assertEqual(result.stdout.strip(), f"{sys.flags.optimize} True")

    @unittest.skipUnless(shutil.which("spirv-as") and shutil.which("spirv-val"),
                         "requires SPIRV-Tools")
    def test_assembled_compute_module(self):
        source = Path(__file__).with_name("fixtures") / "spirv-compute-empty.spvasm"
        with TemporaryDirectory() as work:
            target = Path(work) / "compute.spv"
            subprocess.run(["spirv-as", "--target-env", "spv1.6", source,
                            "-o", target], check=True)
            subprocess.run(["spirv-val", "--target-env", "spv1.6", target], check=True)
            decoded = decode_module(target.read_bytes(), {})
        self.assertEqual([ins.opcode for ins in decoded.instructions],
                         [17, 14, 15, 16, 19, 33, 54, 248, 253, 56])
        self.assertEqual([ins.byte_offset for ins in decoded.instructions],
                         [20, 28, 40, 60, 84, 92, 104, 124, 132, 136])
        self.assertEqual(decoded.instructions[3].operand_words[1:], (17, 1, 1, 1))

    def test_instruction_boundaries_in_both_byte_orders(self):
        opcodes = catalog_opcodes({"instructions": [{
            "opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid",
        }]})
        for prefix, order in (("<", "little"), (">", "big")):
            result = decode_module(module(0x00020013, 1, 0x0001CDEF, prefix=prefix),
                                   opcodes)
            self.assertEqual((result.byte_order, result.id_bound), (order, 3))
            first, unknown = result.instructions
            self.assertEqual((first.byte_offset, first.opname, first.operand_words),
                             (20, "OpTypeVoid", (1,)))
            self.assertEqual((unknown.byte_offset, unknown.opcode), (28, 0xCDEF))
            self.assertIsNone(unknown.catalog_id)

    def test_malformed_headers_and_instruction_lengths(self):
        for data in (b"", b"X" + module()[1:], module() + b"x",
                     module(version=0x10010600), module(version=0x00010700),
                     module(bound=0), module(schema=1), module(19),
                     module(0x00030013, 1)):
            with self.subTest(data=data), self.assertRaises(SpirvFormatError):
                decode_module(data, {})

    def test_catalog_duplicates_are_rejected(self):
        record = {"opcode": 19, "id": "spirv:opcode:19", "opname": "OpTypeVoid"}
        with self.assertRaises(SpirvFormatError):
            catalog_opcodes({"instructions": [record, record]})

    def test_cli_rejects_nonregular_and_oversized_inputs(self):
        with TemporaryDirectory() as work:
            root = Path(work)
            catalog = root / "catalog.json"
            binary = root / "module.spv"
            catalog.write_text('{"instructions": []}', encoding="utf-8")
            binary.write_bytes(module())
            def run(c, m):
                return subprocess.run(
                    python_command("-m", "tools.isa.spirv_decode",
                                   "--catalog", str(c), str(m)),
                    cwd=Path(__file__).resolve().parents[2],
                    capture_output=True, text=True, timeout=10,
                )
            self.assertEqual(run(catalog, binary).returncode, 0)
            nonregular = [root]
            if hasattr(os, "mkfifo"):
                fifo = root / "fifo"
                os.mkfifo(fifo)
                nonregular.append(fifo)
            for path in nonregular:
                for c, m, kind in ((path, binary, "catalog"), (catalog, path, "module")):
                    with self.subTest(path=path, kind=kind):
                        result = run(c, m)
                        self.assertEqual(result.returncode, 1, result.stderr)
                        self.assertEqual(result.stdout, "")
                        self.assertIn(f"SPIR-V {kind} must be a regular file", result.stderr)
            for path, limit, kind in ((catalog, MAX_CATALOG_BYTES, "catalog"),
                                      (binary, MAX_MODULE_BYTES, "module")):
                original = path.read_bytes()
                with path.open("wb") as stream:
                    stream.truncate(limit + 1)
                result = run(catalog, binary)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertEqual(result.stdout, "")
                self.assertIn(f"SPIR-V {kind} exceeds the decoder byte limit", result.stderr)
                path.write_bytes(original)
            self.assertEqual(run(catalog, binary).returncode, 0)

    def test_input_reader_rejects_same_length_metadata_change(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                original = b"abc"
                path.write_bytes(original)
                before = path.stat().st_mtime_ns
                fdopen = os.fdopen
                descriptors = []

                class TouchAfterRead:
                    def __init__(self, fd, *args, **kwargs):
                        descriptors.append(fd)
                        self.stream = fdopen(fd, *args, **kwargs)

                    def __enter__(self):
                        return self

                    def __exit__(self, *args):
                        self.stream.close()

                    def read(self, count):
                        data = self.stream.read(count)
                        os.utime(path, ns=(1, 1))
                        return data

                with patch("tools.isa.spirv_decode.os.fdopen",
                           side_effect=TouchAfterRead):
                    with self.assertRaisesRegex(
                            SpirvFormatError,
                            f"SPIR-V {kind} changed or was incompletely read"):
                        _read_input(path, len(original), kind)
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertNotEqual(path.stat().st_mtime_ns, before)
                self.assertEqual(path.read_bytes(), original)
                self.assertEqual(_read_input(path, len(original), kind), original)


    @unittest.skipUnless(hasattr(os, "mkfifo") and hasattr(os, "O_NONBLOCK"),
                         "requires nonblocking POSIX FIFO acquisition")
    def test_input_reader_refuses_fifo_substituted_at_open(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                path.write_bytes(b"abc")
                fifo = Path(work) / "fifo"
                os.mkfifo(fifo)
                original_open = os.open
                descriptors = []

                def substitute(name, flags, *args, **kwargs):
                    self.assertEqual(name, path)
                    self.assertTrue(flags & os.O_NONBLOCK)
                    fd = original_open(fifo, flags, *args, **kwargs)
                    descriptors.append(fd)
                    return fd

                with patch.object(os, "open", side_effect=substitute) as opened, \
                     patch.object(os, "fdopen", side_effect=AssertionError("unexpected FIFO read")) as read:
                    with self.assertRaisesRegex(SpirvFormatError,
                                                f"SPIR-V {kind} must be a regular file"):
                        _read_input(path, 3, kind)
                    opened.assert_called_once()
                    read.assert_not_called()
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(path.read_bytes(), b"abc")
                self.assertEqual(_read_input(path, 3, kind), b"abc")


    @unittest.skipUnless(os.name == "posix", "requires POSIX file identity")
    def test_input_reader_refuses_regular_file_substituted_at_open(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                path.write_bytes(b"abc")
                other = Path(work) / "other"
                other.write_bytes(b"abc")
                original_open = os.open
                descriptors = []

                def substitute(name, flags, *args, **kwargs):
                    self.assertEqual(name, path)
                    fd = original_open(other, flags, *args, **kwargs)
                    descriptors.append(fd)
                    return fd

                with patch.object(os, "open", side_effect=substitute) as opened, \
                     patch.object(os, "fdopen", side_effect=AssertionError("unexpected substituted file read")) as read:
                    with self.assertRaisesRegex(SpirvFormatError,
                                                f"SPIR-V {kind} changed before reading"):
                        _read_input(path, 3, kind)
                    opened.assert_called_once()
                    read.assert_not_called()
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(path.read_bytes(), b"abc")
                self.assertEqual(_read_input(path, 3, kind), b"abc")


    @unittest.skipUnless(os.name == "posix", "requires POSIX symlink replacement")
    def test_input_reader_refuses_path_changed_after_read(self):
        for kind in ("catalog", "module"):
            for mode in ("retarget", "remove", "directory"):
                with self.subTest(kind=kind, mode=mode), TemporaryDirectory() as work:
                    root = Path(work)
                    path = root / kind
                    original = root / "original"
                    other = root / "other"
                    original.write_bytes(b"abc")
                    other.write_bytes(b"abc")
                    path.symlink_to(original)
                    before = original.stat()
                    fdopen = os.fdopen
                    descriptors = []

                    class ChangeAfterRead:
                        def __init__(self, fd, *args, **kwargs):
                            descriptors.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)

                        def __enter__(self):
                            return self

                        def __exit__(self, *args):
                            self.stream.close()

                        def read(self, count):
                            data = self.stream.read(count)
                            path.unlink()
                            if mode == "retarget":
                                path.symlink_to(other)
                            elif mode == "directory":
                                path.mkdir()
                            return data

                    with patch.object(os, "fdopen", side_effect=ChangeAfterRead):
                        if mode == "remove":
                            with self.assertRaises(FileNotFoundError):
                                _read_input(path, 3, kind)
                        else:
                            with self.assertRaisesRegex(
                                    SpirvFormatError,
                                    f"SPIR-V {kind} changed or was incompletely read"):
                                _read_input(path, 3, kind)
                    self.assertEqual(len(descriptors), 1)
                    with self.assertRaises(OSError):
                        os.fstat(descriptors[0])
                    after = original.stat()
                    for field in ("st_dev", "st_ino", "st_size", "st_mtime_ns", "st_ctime_ns"):
                        self.assertEqual(getattr(before, field), getattr(after, field))
                    self.assertEqual(original.read_bytes(), b"abc")
                    self.assertEqual(other.read_bytes(), b"abc")
                    if mode == "directory":
                        path.rmdir()
                    elif mode == "retarget":
                        path.unlink()
                    path.symlink_to(original)
                    self.assertEqual(_read_input(path, 3, kind), b"abc")


    def test_input_reader_closes_on_short_read_and_io_failure(self):
        for kind in ("catalog", "module"):
            for mode in ("short", "error"):
                with self.subTest(kind=kind, mode=mode), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"{} " if kind == "catalog" else module() + struct.pack("<I", 0x00010000)
                    path.write_bytes(original)
                    fdopen = os.fdopen
                    descriptors = []
                    requests = []

                    class InterruptedRead:
                        def __init__(self, fd, *args, **kwargs):
                            descriptors.append(fd)
                            self.stream = fdopen(fd, *args, **kwargs)

                        def __enter__(self):
                            return self

                        def __exit__(self, *args):
                            self.stream.close()

                        def read(self, count):
                            requests.append(count)
                            if mode == "error":
                                raise OSError("injected read error")
                            return self.stream.read(len(original) - (1 if kind == "catalog" else 4))

                    with patch.object(os, "fdopen", side_effect=InterruptedRead):
                        if mode == "error":
                            with self.assertRaisesRegex(OSError, "injected read error"):
                                _read_input(path, len(original), kind)
                        else:
                            with self.assertRaisesRegex(
                                    SpirvFormatError,
                                    f"SPIR-V {kind} changed or was incompletely read"):
                                _read_input(path, len(original), kind)
                    self.assertEqual(requests, [len(original) + 1])
                    self.assertEqual(len(descriptors), 1)
                    with self.assertRaises(OSError):
                        os.fstat(descriptors[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)



    def test_input_reader_rejects_metadata_change_between_final_snapshots(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                original = b"abc"
                path.write_bytes(original)
                before = path.stat()
                fstat = os.fstat
                descriptors = []

                def touch_after_snapshot(fd):
                    snapshot = fstat(fd)
                    descriptors.append(fd)
                    if len(descriptors) == 2:
                        os.utime(path, ns=(1_000_000_000, 1_000_000_000))
                    return snapshot

                with patch.object(os, "fstat", side_effect=touch_after_snapshot):
                    with self.assertRaisesRegex(
                            SpirvFormatError,
                            f"SPIR-V {kind} changed or was incompletely read"):
                        _read_input(path, len(original), kind)
                self.assertEqual(len(descriptors), 2)
                self.assertEqual(descriptors[0], descriptors[1])
                with self.assertRaises(OSError):
                    fstat(descriptors[0])
                self.assertEqual(path.stat().st_size, before.st_size)
                self.assertNotEqual(path.stat().st_mtime_ns, before.st_mtime_ns)
                self.assertEqual(path.read_bytes(), original)
                self.assertEqual(_read_input(path, len(original), kind), original)


    def test_input_reader_rejects_metadata_drift_before_open(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                original = b"abc"
                path.write_bytes(original)
                before = path.stat()
                original_open = os.open
                descriptors = []

                def touch_before_open(name, flags, *args, **kwargs):
                    self.assertEqual(name, path)
                    os.utime(path, ns=(1_000_000_000, 1_000_000_000))
                    fd = original_open(name, flags, *args, **kwargs)
                    descriptors.append(fd)
                    return fd

                with patch.object(os, "open", side_effect=touch_before_open) as opened, \
                     patch.object(os, "fdopen", side_effect=AssertionError("unexpected read")) as reader:
                    with self.assertRaisesRegex(
                            SpirvFormatError, f"SPIR-V {kind} changed before reading"):
                        _read_input(path, len(original), kind)
                    opened.assert_called_once()
                    reader.assert_not_called()
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(path.stat().st_size, before.st_size)
                self.assertNotEqual(path.stat().st_mtime_ns, before.st_mtime_ns)
                self.assertEqual(path.read_bytes(), original)
                self.assertEqual(_read_input(path, len(original), kind), original)



    def test_input_reader_refuses_oversized_initial_snapshot_before_open(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                original = b"abcd"
                path.write_bytes(original)
                with patch.object(os, "open", side_effect=AssertionError("unexpected open")) as opened:
                    with self.assertRaisesRegex(
                            SpirvFormatError, f"SPIR-V {kind} exceeds the decoder byte limit"):
                        _read_input(path, 3, kind)
                    opened.assert_not_called()
                self.assertEqual(path.read_bytes(), original)
                self.assertEqual(_read_input(path, 4, kind), original)


    def test_input_reader_refuses_growth_beyond_limit_during_read(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                original = b"abcd"
                path.write_bytes(original)
                fdopen = os.fdopen
                descriptors = []
                requests = []

                class GrowBeforeRead:
                    def __init__(self, fd, *args, **kwargs):
                        descriptors.append(fd)
                        self.stream = fdopen(fd, *args, **kwargs)

                    def __enter__(self):
                        return self

                    def __exit__(self, *args):
                        self.stream.close()

                    def read(self, count):
                        requests.append(count)
                        with path.open("ab") as writer:
                            writer.write(b"efgh")
                        return self.stream.read(count)

                with patch.object(os, "fdopen", side_effect=GrowBeforeRead):
                    with self.assertRaisesRegex(
                            SpirvFormatError, f"SPIR-V {kind} exceeds the decoder byte limit"):
                        _read_input(path, len(original), kind)
                self.assertEqual(requests, [len(original) + 1])
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(path.read_bytes(), original + b"efgh")
                path.write_bytes(original)
                self.assertEqual(_read_input(path, len(original), kind), original)


    def test_input_reader_closes_on_descriptor_snapshot_failure(self):
        for kind in ("catalog", "module"):
            for fail_at in (1, 2):
                with self.subTest(kind=kind, fail_at=fail_at), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fstat = os.fstat
                    fdopen = os.fdopen
                    descriptors = []

                    def fail_snapshot(fd):
                        descriptors.append(fd)
                        if len(descriptors) == fail_at:
                            raise OSError("injected descriptor snapshot failure")
                        return fstat(fd)

                    with patch.object(os, "fstat", side_effect=fail_snapshot), \
                         patch.object(os, "fdopen", wraps=fdopen) as reader:
                        with self.assertRaisesRegex(OSError, "injected descriptor snapshot failure"):
                            _read_input(path, len(original), kind)
                        self.assertEqual(reader.call_count, fail_at - 1)
                    self.assertEqual(len(descriptors), fail_at)
                    self.assertEqual(len(set(descriptors)), 1)
                    with self.assertRaises(OSError):
                        fstat(descriptors[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)


    def test_input_reader_closes_on_stream_creation_failure(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                original = b"abcd"
                path.write_bytes(original)
                descriptors = []

                def fail_stream(fd, mode, *, closefd):
                    self.assertEqual(mode, "rb")
                    self.assertFalse(closefd)
                    self.assertEqual(os.fstat(fd).st_size, len(original))
                    descriptors.append(fd)
                    raise OSError("injected stream creation failure")

                with patch.object(os, "fdopen", side_effect=fail_stream) as reader:
                    with self.assertRaisesRegex(OSError, "injected stream creation failure"):
                        _read_input(path, len(original), kind)
                    reader.assert_called_once()
                self.assertEqual(len(descriptors), 1)
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(path.read_bytes(), original)
                self.assertEqual(_read_input(path, len(original), kind), original)


    def test_input_reader_faults_before_descriptor_acquisition(self):
        for kind in ("catalog", "module"):
            for mode in ("stat", "open"):
                with self.subTest(kind=kind, mode=mode), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    original_stat = Path.stat
                    error = OSError("injected " + mode + " failure")

                    def fail_stat(target, *args, **kwargs):
                        if target == path and mode == "stat":
                            raise error
                        return original_stat(target, *args, **kwargs)

                    with patch.object(Path, "stat", fail_stat), \
                         patch.object(os, "open", side_effect=error) as opened, \
                         patch.object(os, "fstat", wraps=os.fstat) as snapshot, \
                         patch.object(os, "fdopen", wraps=os.fdopen) as reader, \
                         patch.object(os, "close", wraps=os.close) as closed:
                        with self.assertRaises(OSError) as caught:
                            _read_input(path, len(original), kind)
                        self.assertIs(caught.exception, error)
                        self.assertEqual(opened.call_count, int(mode == "open"))
                        snapshot.assert_not_called()
                        reader.assert_not_called()
                        closed.assert_not_called()
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)


    def test_input_reader_rejects_postread_descriptor_identity_drift(self):
        import stat
        from types import SimpleNamespace

        for kind in ("catalog", "module"):
            for field in ("st_mode", "st_dev", "st_ino"):
                with self.subTest(kind=kind, field=field), TemporaryDirectory() as work:
                    path = Path(work) / kind
                    original = b"abcd"
                    path.write_bytes(original)
                    fstat, close = os.fstat, os.close
                    descriptors = []

                    def drift_after_read(fd):
                        snapshot = fstat(fd)
                        descriptors.append(fd)
                        if len(descriptors) != 2:
                            return snapshot
                        values = {key: getattr(snapshot, key) for key in (
                            "st_mode", "st_dev", "st_ino", "st_size", "st_mtime_ns", "st_ctime_ns")}
                        values[field] = stat.S_IFIFO if field == "st_mode" else values[field] + 1
                        return SimpleNamespace(**values)

                    with patch.object(os, "fstat", side_effect=drift_after_read), \
                         patch.object(os, "close", wraps=close) as closed:
                        with self.assertRaisesRegex(
                                SpirvFormatError, f"SPIR-V {kind} changed or was incompletely read"):
                            _read_input(path, len(original), kind)
                        self.assertEqual(len(descriptors), 2)
                        self.assertEqual(descriptors[0], descriptors[1])
                        closed.assert_called_once_with(descriptors[0])
                    with self.assertRaises(OSError):
                        fstat(descriptors[0])
                    self.assertEqual(path.read_bytes(), original)
                    self.assertEqual(_read_input(path, len(original), kind), original)


    def test_input_reader_closes_on_final_path_snapshot_failure(self):
        for kind in ("catalog", "module"):
            with self.subTest(kind=kind), TemporaryDirectory() as work:
                path = Path(work) / kind
                original = b"abcd"
                path.write_bytes(original)
                original_stat = Path.stat
                original_open = os.open
                descriptors = []
                snapshots = []
                error = OSError("injected final pathname snapshot failure")

                def fail_final_stat(target, *args, **kwargs):
                    if target == path:
                        snapshots.append(target)
                        if len(snapshots) == 2:
                            raise error
                    return original_stat(target, *args, **kwargs)

                def capture_open(name, flags, *args, **kwargs):
                    fd = original_open(name, flags, *args, **kwargs)
                    descriptors.append(fd)
                    return fd

                with patch.object(Path, "stat", fail_final_stat), \
                     patch.object(os, "open", side_effect=capture_open), \
                     patch.object(os, "fstat", wraps=os.fstat) as descriptor_stat, \
                     patch.object(os, "close", wraps=os.close) as closed:
                    with self.assertRaises(OSError) as caught:
                        _read_input(path, len(original), kind)
                    self.assertIs(caught.exception, error)
                    self.assertEqual(snapshots, [path, path])
                    self.assertEqual(len(descriptors), 1)
                    self.assertEqual(descriptor_stat.call_count, 2)
                    closed.assert_called_once_with(descriptors[0])
                with self.assertRaises(OSError):
                    os.fstat(descriptors[0])
                self.assertEqual(path.read_bytes(), original)
                self.assertEqual(_read_input(path, len(original), kind), original)


def record(opcode):
    return {"opcode": opcode, "id": f"spirv:opcode:{opcode}",
            "opname": f"OpSynthetic{opcode}"}


class SpirvCatalogLimitTests(unittest.TestCase):
    def test_full_opcode_space_and_one_extra_record(self):
        entries = [record(opcode) for opcode in range(65536)]
        opcodes = catalog_opcodes({"instructions": entries})
        self.assertEqual(len(opcodes), 65536)
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                data = struct.pack(prefix + "8I", MAGIC, 0x00010600, 0, 1, 0,
                                   0x00010000, 0x00018000, 0x0001FFFF)
                result = decode_module(data, opcodes)
                self.assertEqual(
                    [(ins.opcode, ins.catalog_id, ins.opname) for ins in result.instructions],
                    [(n, f"spirv:opcode:{n}", f"OpSynthetic{n}")
                     for n in (0, 32768, 65535)])
        with self.assertRaisesRegex(SpirvFormatError, "instruction inventory"):
            catalog_opcodes({"instructions": entries + [record(0)]})

    def test_invalid_records_and_clean_retry(self):
        invalid = [None, [], {}, record(True), record(False), record(-1),
                   record(65536), record(1.0), record("1"),
                   dict(record(1), id="spirv:opcode:01"),
                   dict(record(1), id="spirv:opcode:2"),
                   dict(record(1), opname=None), dict(record(1), opname="TypeVoid"),
                   record(0)]  # duplicate of the first record
        for entry in invalid:
            with self.subTest(entry=entry):
                with self.assertRaisesRegex(SpirvFormatError, "instruction record|opcode record"):
                    catalog_opcodes({"instructions": [record(0), entry]})
                self.assertEqual(catalog_opcodes({"instructions": [record(0), record(1)]}),
                                 {0: ("spirv:opcode:0", "OpSynthetic0"),
                                  1: ("spirv:opcode:1", "OpSynthetic1")})

class SpirvDecodeLimitTests(unittest.TestCase):
    def test_exact_instruction_limit_and_one_more(self):
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                word = struct.pack(prefix + "I", 0x0001CDEF)
                data = module(prefix=prefix) + word * 100_000
                result = decode_module(data, {})
                self.assertEqual(len(result.instructions), 100_000)
                self.assertEqual(result.instructions[-1].byte_offset, len(data) - 4)
                self.assertEqual(result.instructions[-1].opcode, 0xCDEF)
                with self.assertRaisesRegex(SpirvFormatError, "instruction limit"):
                    decode_module(data + word, {})

    def test_exact_module_byte_limit_and_maximum_word_count(self):
        for prefix in ("<", ">"):
            with self.subTest(prefix=prefix):
                # 16 maximum-size instructions and one 11-word instruction,
                # plus the five-word header, occupy exactly 4 MiB.
                large = (struct.pack(prefix + "I", 0xFFFFCDEF)
                         + b"\0" * (4 * 65533)
                         + struct.pack(prefix + "I", 0xFEDCBA98))
                tail = struct.pack(prefix + "11I", 0x000B1234, *range(10))
                data = module(prefix=prefix) + large * 16 + tail
                self.assertEqual(len(data), 4 * 1024 * 1024)
                result = decode_module(data, {})
                self.assertEqual(len(result.instructions), 17)
                for i, instruction in enumerate(result.instructions[:-1]):
                    self.assertEqual(instruction.byte_offset, 20 + i * len(large))
                    self.assertEqual(instruction.word_count, 65535)
                    self.assertEqual(instruction.opcode, 0xCDEF)
                    self.assertEqual(len(instruction.operand_words), 65534)
                    self.assertEqual(instruction.operand_words[-1], 0xFEDCBA98)
                self.assertEqual(result.instructions[-1].byte_offset, len(data) - len(tail))
                self.assertEqual(result.instructions[-1].operand_words, tuple(range(10)))
                with self.assertRaisesRegex(SpirvFormatError, "word count"):
                    decode_module(data[:-4], {})
                with self.assertRaisesRegex(SpirvFormatError, "byte limit"):
                    decode_module(data + struct.pack(prefix + "I", 0x00010000), {})

class SpirvOutputBudgetTests(unittest.TestCase):
    def test_exact_ascii_output_limit(self):
        for name in ("OpTypeVoid", "Op\U0001f600\n\"\\"):
            with self.subTest(name=name):
                decoded = decode_module(module(0x00010013),
                                        {19: ("spirv:opcode:19", name)})
                expected = json.dumps(asdict(decoded), ensure_ascii=True)
                with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", len(expected)):
                    self.assertEqual(_encode_module(decoded), expected)
                with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", len(expected) - 1):
                    with self.assertRaisesRegex(SpirvFormatError, "JSON output byte limit"):
                        _encode_module(decoded)

    def test_cli_refuses_output_amplification_without_partial_stdout(self):
        with TemporaryDirectory() as work:
            root = Path(work)
            catalog = root / "catalog.json"
            binary = root / "module.spv"
            name = "Op" + "x" * 1024
            catalog.write_text(json.dumps({"instructions": [
                {"opcode": 19, "id": "spirv:opcode:19", "opname": name}
            ]}), encoding="utf-8")
            binary.write_bytes(module(*([0x00010013] * 100)))
            args = ["--catalog", str(catalog), str(binary)]
            output, errors = io.StringIO(), io.StringIO()
            with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", 4096):
                with redirect_stdout(output), redirect_stderr(errors):
                    self.assertEqual(main(args), 1)
            self.assertEqual(output.getvalue(), "")
            self.assertIn("JSON output byte limit", errors.getvalue())
            output, errors = io.StringIO(), io.StringIO()
            with redirect_stdout(output), redirect_stderr(errors):
                self.assertEqual(main(args), 0)
            self.assertEqual(errors.getvalue(), "")
            self.assertEqual(len(json.loads(output.getvalue())["instructions"]), 100)



    @unittest.skipUnless(hasattr(sys, "set_int_max_str_digits"),
                         "requires Python integer conversion limit")
    def test_cli_strict_catalog_refusal_before_module_read(self):
        old_limit = sys.get_int_max_str_digits()
        try:
            sys.set_int_max_str_digits(640)
            with TemporaryDirectory() as work:
                root = Path(work)
                catalog, binary = root / "catalog.json", root / "module.spv"
                valid = b'{"instructions":[]}'
                binary_data = module()
                binary.write_bytes(binary_data)
                args = ["--catalog", str(catalog), str(binary)]
                for raw, reason in (
                    (b'{"instructions":[],"x":' + b"9" * 641 + b"}", "invalid JSON numeric value"),
                    (b'{"instructions":[],"x":-' + b"9" * 641 + b"}", "invalid JSON numeric value"),
                    (b'{"instructions":[],"x":1e999}', "non-finite JSON numeric value"),
                    (b'{"instructions":[],"x":NaN}', "non-standard JSON constant"),
                    (br'{"instructions":[],"x":"\ud800"}', "unpaired JSON Unicode surrogate"),
                    (b'{"instructions":[],"instructions":[]}', "duplicate JSON object key"),
                    (b'{"instructions":[],"x":"\xff"}', "grammar is not UTF-8"),
                    (b'{"instructions":[],}', "invalid JSON:"),
                ):
                    with self.subTest(reason=reason):
                        catalog.write_bytes(raw)
                        out, err = io.StringIO(), io.StringIO()
                        with patch("tools.isa.spirv_decode._read_input", wraps=_read_input) as reader:
                            with redirect_stdout(out), redirect_stderr(err):
                                self.assertEqual(main(args), 1)
                        self.assertEqual([call.args[0] for call in reader.call_args_list], [catalog])
                        self.assertEqual(out.getvalue(), "")
                        self.assertIn(reason, err.getvalue())
                        self.assertEqual(catalog.read_bytes(), raw)
                        self.assertEqual(binary.read_bytes(), binary_data)
                        catalog.write_bytes(valid)
                        out, err = io.StringIO(), io.StringIO()
                        with redirect_stdout(out), redirect_stderr(err):
                            self.assertEqual(main(args), 0)
                        self.assertEqual(err.getvalue(), "")
                        self.assertEqual(json.loads(out.getvalue())["instructions"], [])
        finally:
            sys.set_int_max_str_digits(old_limit)


class SpirvLazyEncodingTests(unittest.TestCase):
    def test_matches_eager_serialization(self):
        for count in (0, 1, 100):
            for name in (None, "OpTypeVoid", "Op\\U0001f600\\n\\\"\\\\", "Op\\ud800"):
                with self.subTest(count=count, name=name):
                    opcodes = {} if name is None else {19: ("spirv:opcode:19", name)}
                    decoded = decode_module(module(*([0x00030013, 0, 0xffffffff] * count)), opcodes)
                    self.assertEqual(_encode_module(decoded), json.dumps(asdict(decoded), ensure_ascii=True))

    def test_tiny_budget_refuses_without_copying_instruction_tree(self):
        if tracemalloc.is_tracing():
            self.skipTest("requires independent allocation tracing")
        decoded = decode_module(module(*([0x00010013] * 10000)),
                                {19: ("spirv:opcode:19", "Op" + "x" * 1024)})
        with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", 1):
            tracemalloc.start()
            try:
                with self.assertRaisesRegex(SpirvFormatError, "JSON output byte limit"):
                    _encode_module(decoded)
                _, peak = tracemalloc.get_traced_memory()
            finally:
                tracemalloc.stop()
        self.assertLess(peak, 100_000)


class SpirvEscapedChunkTests(unittest.TestCase):
    def test_single_oversized_name_refused_before_large_encoder_chunk(self):
        if tracemalloc.is_tracing():
            self.skipTest("requires independent allocation tracing")
        decoded = decode_module(module(0x00010013),
                                {19: ("spirv:opcode:19", "Op" + "\U0001f600" * 1_000_000)})
        with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", 65536):
            tracemalloc.start()
            try:
                with self.assertRaisesRegex(SpirvFormatError, "JSON output byte limit"):
                    _encode_module(decoded)
                _, peak = tracemalloc.get_traced_memory()
            finally:
                tracemalloc.stop()
        self.assertLess(peak, 1_000_000)
        # A subsequent valid annotation must still serialize identically.
        small = decode_module(module(0x00010013),
                              {19: ("spirv:opcode:19", "Op\U0001f600")})
        self.assertEqual(_encode_module(small), json.dumps(asdict(small), ensure_ascii=True))


    def test_multi_slice_ascii_escape_boundaries(self):
        for length in (4095, 4096, 4097, 8193):
            with self.subTest(length=length):
                name = ("Op" + ('x\n\"\\\u00e9\U0001f600\ud800' * 1200))[:length]
                decoded = decode_module(module(0x00010013),
                                        {19: ("spirv:opcode:19", name)})
                expected = json.dumps(asdict(decoded), ensure_ascii=True)
                with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", len(expected)):
                    with patch.object(json, "dumps", wraps=json.dumps) as slices:
                        self.assertEqual(_encode_module(decoded), expected)
                    self.assertEqual(
                        [len(call.args[0]) for call in slices.call_args_list],
                        [min(4096, length - i) for i in range(0, length, 4096)])
                    self.assertTrue(all(call.kwargs == {"ensure_ascii": True}
                                        for call in slices.call_args_list))
                with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", len(expected) - 1):
                    with self.assertRaisesRegex(SpirvFormatError, "JSON output byte limit"):
                        _encode_module(decoded)
                self.assertEqual(_encode_module(decoded), expected)


class SpirvMixedOutputTests(unittest.TestCase):
    def test_mixed_instruction_payload_exact_budget(self):
        for prefix in ("<", ">"):
            for name in ("OpTypeVoid", "Op\U0001f600\n\"\\", "Op\ud800"):
                with self.subTest(prefix=prefix, name=name):
                    decoded = decode_module(module(0x00030013, 0, 0xffffffff,
                                                   0x0001ffff, 0x00010013,
                                                   prefix=prefix),
                                            {19: ("spirv:opcode:19", name)})
                    expected = json.dumps(asdict(decoded), ensure_ascii=True)
                    self.assertTrue(expected.isascii())
                    with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", len(expected) - 1):
                        with self.assertRaisesRegex(SpirvFormatError, "JSON output byte limit"):
                            _encode_module(decoded)
                    with patch("tools.isa.spirv_decode.MAX_OUTPUT_BYTES", len(expected)):
                        result = _encode_module(decoded)
                    self.assertEqual(result, expected)
                    records = json.loads(result)["instructions"]
                    self.assertEqual(records[0]["operand_words"], [0, 0xffffffff])
                    self.assertIsNone(records[1]["catalog_id"])
                    self.assertIsNone(records[1]["opname"])
                    self.assertEqual(records[2]["opname"], name)



class SpirvDefaultOutputBudgetTests(unittest.TestCase):
    def test_cli_default_budget_refuses_amplification_without_partial_stdout(self):
        # Cover both raw ASCII amplification and amplification that only
        # exceeds the default 64 MiB budget after JSON ASCII escaping.
        for name, count in (("Op" + "x" * 8192, 8192),
                            ("Op" + "\U0001f600" * 4096, 2048)):
            if not name.isascii():
                self.assertLess(len(name.encode("utf-8")) * count, 64 * 1024 * 1024)
                self.assertGreater(len(json.dumps(name, ensure_ascii=True)) * count,
                                   64 * 1024 * 1024)
            for prefix in ("<", ">"):
                with self.subTest(prefix=prefix, count=count), TemporaryDirectory() as work:
                    root = Path(work)
                    catalog = root / "catalog.json"
                    binary = root / "module.spv"
                    stdout = root / "stdout.txt"
                    catalog_data = json.dumps({"instructions": [
                        {"opcode": 19, "id": "spirv:opcode:19", "opname": name}
                    ]}).encode("utf-8")
                    binary_data = module(*([0x00010013] * count), prefix=prefix)
                    catalog.write_bytes(catalog_data)
                    binary.write_bytes(binary_data)
                    command = python_command("-m", "tools.isa.spirv_decode",
                                             "--catalog", str(catalog), str(binary))
                    cwd = Path(__file__).resolve().parents[2]
                    # A regression that removes the limit must not force the
                    # test runner to capture the entire amplified output in RAM.
                    with stdout.open("wb") as output:
                        result = subprocess.run(command, cwd=cwd, stdout=output,
                                                stderr=subprocess.PIPE, text=True, timeout=30)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertEqual(stdout.stat().st_size, 0)
                    self.assertIn("JSON output byte limit", result.stderr)
                    self.assertEqual(catalog.read_bytes(), catalog_data)
                    self.assertEqual(binary.read_bytes(), binary_data)
                    binary.write_bytes(module(0x00010013, prefix=prefix))
                    retry = subprocess.run(command, cwd=cwd, capture_output=True,
                                           text=True, timeout=30)
                    self.assertEqual(retry.returncode, 0, retry.stderr)
                    self.assertEqual(retry.stderr, "")
                    decoded = json.loads(retry.stdout)
                    self.assertEqual(len(decoded["instructions"]), 1)
                    self.assertEqual(decoded["instructions"][0]["opname"], name)


if __name__ == "__main__":
    unittest.main()
