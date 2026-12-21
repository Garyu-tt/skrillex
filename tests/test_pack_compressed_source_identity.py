"""Host-only controls for the compressed-disk packer source identity."""
import hashlib
import importlib.util
import os
import stat
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

TOOL_PATH = Path(__file__).resolve().parents[1] / "tools/linux/pack_compressed_disk.py"
SPEC = importlib.util.spec_from_file_location("pack_compressed_disk", TOOL_PATH)
TOOL = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TOOL)


class SourceIdentityTests(unittest.TestCase):
    def test_receipt_cleanup_stays_in_original_directory_after_parent_replacement(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "disk.img"
            source.write_bytes(b"A" * 512)
            parent = base / "out"
            parent.mkdir()
            moved = base / "preserved"
            output = parent / "packed"
            fsync = os.fsync
            decoy = []
            def replace(fd):
                fsync(fd)
                pending = list(parent.glob(".pack-receipt-*"))
                if pending and not decoy:
                    name = pending[0].name
                    parent.rename(moved)
                    parent.mkdir()
                    path = parent / name
                    path.write_bytes(b"unrelated replacement")
                    decoy.append(path)
            with mock.patch.object(TOOL.os, "fsync", side_effect=replace):
                with self.assertRaisesRegex(ValueError, "changed"):
                    TOOL.pack(source, output)
            self.assertEqual(len(decoy), 1)
            self.assertEqual(decoy[0].read_bytes(), b"unrelated replacement")
            self.assertFalse(list(moved.glob(".pack-receipt-*")))
            self.assertFalse((parent / "packed.json").exists())
            self.assertFalse((moved / "packed.json").exists())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_output_parent_replacement_before_archive_creation_refuses_receipt(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "disk.img"
            source.write_bytes(b"A" * 512)
            parent = base / "out"
            parent.mkdir()
            output = parent / "packed"
            library = TOOL.library
            def replace_parent():
                parent.rename(base / "preserved")
                parent.mkdir()
                return library()
            with mock.patch.object(TOOL, "library", side_effect=replace_parent):
                with self.assertRaisesRegex(ValueError, "directory changed"):
                    TOOL.pack(source, output)
            self.assertFalse(output.exists())
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertFalse((base / "preserved" / "packed.json").exists())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_archive_creation_remains_in_original_directory_if_parent_moves(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "disk.img"
            source.write_bytes(b"A" * 512)
            parent = base / "out"
            parent.mkdir()
            moved = base / "preserved"
            output = parent / "packed"
            actual_open = os.open
            replaced = []
            def move_at_creation(path, flags, *args, **kwargs):
                if flags & os.O_CREAT and Path(path).name == output.name and not replaced:
                    parent.rename(moved)
                    parent.mkdir()
                    replaced.append(True)
                return actual_open(path, flags, *args, **kwargs)
            with mock.patch.object(TOOL.os, "open", side_effect=move_at_creation):
                with self.assertRaisesRegex(ValueError, "changed"):
                    TOOL.pack(source, output)
            self.assertEqual(replaced, [True])
            self.assertFalse(output.exists())
            self.assertFalse((parent / "packed.json").exists())
            self.assertFalse((moved / "packed.json").exists())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_mode_change_during_receipt_sync_refuses_publication(self):
        for target in ('source', 'output'):
            with self.subTest(target=target), tempfile.TemporaryDirectory() as tmp:
                base = Path(tmp)
                source, output = base / "disk.img", base / "packed"
                source.write_bytes(b"A" * 512)
                fsync = os.fsync
                changed = []
                def change_mode(fd):
                    fsync(fd)
                    info = os.fstat(fd)
                    if stat.S_ISREG(info.st_mode) and info.st_ino not in (source.stat().st_ino, output.stat().st_ino):
                        path = source if target == 'source' else output
                        path.chmod(stat.S_IMODE(path.stat().st_mode) ^ 0o100)
                        changed.append(True)
                # Even coarse metadata clocks must not hide a changed mode.
                actual_identity = TOOL.identity
                def coarse_identity(info):
                    return actual_identity(info)[:-1] + (0,)
                with mock.patch.object(TOOL.os, "fsync", side_effect=change_mode), \
                        mock.patch.object(TOOL, "identity", side_effect=coarse_identity):
                    with self.assertRaisesRegex(ValueError, "changed"):
                        TOOL.pack(source, output)
                self.assertEqual(changed, [True])
                self.assertFalse(Path(str(output) + ".json").exists())
                self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_archive_readback_respects_sealed_length(self):
        from contextlib import contextmanager
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            actual_fdopen = os.fdopen
            requests = []

            @contextmanager
            def checked_fdopen(fd, mode, *args, **kwargs):
                with actual_fdopen(fd, mode, *args, **kwargs) as stream:
                    if mode != "w+b":
                        yield stream
                        return
                    read = stream.read
                    def bounded(size=-1):
                        remaining = os.fstat(fd).st_size - stream.tell()
                        requests.append((size, remaining))
                        if not 0 <= size <= remaining + 1:
                            raise AssertionError("readback exceeded sealed extent")
                        return read(size)
                    with mock.patch.object(stream, "read", side_effect=bounded):
                        yield stream

            with mock.patch.object(TOOL.os, "fdopen", side_effect=checked_fdopen):
                receipt = TOOL.pack(source, output)
            self.assertTrue(requests)
            self.assertEqual(receipt["sha256"], hashlib.sha256(output.read_bytes()).hexdigest())

    def test_appended_archive_is_not_certified(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            actual_fsync = os.fsync
            def append_during_sync(fd):
                actual_fsync(fd)
                if os.fstat(fd).st_ino == output.stat().st_ino:
                    with output.open("ab") as stream:
                        stream.write(b"unexpected trailer")
            with mock.patch.object(TOOL.os, "fsync", side_effect=append_during_sync):
                with self.assertRaisesRegex(ValueError, "output changed"):
                    TOOL.pack(source, output)
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_parent_replacement_refuses_stale_source_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            parent = base / "original"
            parent.mkdir()
            source = parent / "disk.img"
            data = b"A" * 65536 + b"B" * 512
            source.write_bytes(data)
            pin = hashlib.sha256(data).hexdigest()
            output = base / "packed"
            lib = TOOL.library

            def replace_parent():
                parent.rename(base / "preserved")
                parent.mkdir()
                source.write_bytes(b"C" * len(data))
                return lib()

            with mock.patch.object(TOOL, "library", side_effect=replace_parent):
                with self.assertRaisesRegex(ValueError, "source path changed"):
                    TOOL.pack(source, output, expected=pin)
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertEqual((base / "preserved" / "disk.img").read_bytes(), data)
            self.assertEqual(source.read_bytes(), b"C" * len(data))

    def test_in_place_archive_mutation_during_file_sync_refuses_receipt(self):
        for offset in (0, TOOL.HEADER, TOOL.HEADER + TOOL.ENTRY):
            with self.subTest(offset=offset), tempfile.TemporaryDirectory() as tmp:
                base = Path(tmp)
                source, output = base / "disk.img", base / "packed"
                source.write_bytes(b"A" * 512)
                fsync = os.fsync
                changed = []

                def mutate(fd):
                    fsync(fd)
                    if not changed and os.fstat(fd).st_ino == output.stat().st_ino:
                        snapshot = output.stat()
                        with output.open("r+b") as stream:
                            stream.seek(offset)
                            value = stream.read(1)
                            stream.seek(offset)
                            stream.write(bytes([value[0] ^ 1]))
                        os.utime(output, ns=(snapshot.st_atime_ns, snapshot.st_mtime_ns))
                        changed.append(True)

                with mock.patch.object(TOOL.os, "fsync", side_effect=mutate):
                    with self.assertRaisesRegex(ValueError, "output changed"):
                        TOOL.pack(source, output)
                self.assertEqual(changed, [True])
                self.assertFalse(Path(str(output) + ".json").exists())
                self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_replaced_output_refuses_receipt(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "disk.img"
            source.write_bytes(b"A" * 65536)
            output = base / "packed"
            fsync = os.fsync
            def replace_output(fd):
                fsync(fd)
                output.rename(base / "preserved")
                output.write_bytes(b"wrong archive")
            with mock.patch.object(TOOL.os, "fsync", side_effect=replace_output):
                with self.assertRaisesRegex(ValueError, "output path changed"):
                    TOOL.pack(source, output)
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertEqual(output.read_bytes(), b"wrong archive")

    def test_late_source_mutation_refuses_receipt(self):
        for replace_parent in (False, True):
            with self.subTest(replace_parent=replace_parent), tempfile.TemporaryDirectory() as tmp:
                base = Path(tmp)
                parent = base / "original"
                parent.mkdir()
                source = parent / "disk.img"
                data = b"A" * 65536
                source.write_bytes(data)
                output = base / "packed"
                fsync = os.fsync

                def mutate_source(fd):
                    fsync(fd)
                    if replace_parent:
                        parent.rename(base / "preserved")
                        parent.mkdir()
                    source.write_bytes(b"B" * len(data))

                with mock.patch.object(TOOL.os, "fsync", side_effect=mutate_source):
                    with self.assertRaisesRegex(ValueError, "original.*changed"):
                        TOOL.pack(source, output, expected=hashlib.sha256(data).hexdigest())
                self.assertFalse(Path(str(output) + ".json").exists())
                self.assertEqual(source.read_bytes(), b"B" * len(data))

    def test_failed_receipt_serialization_leaves_no_published_record(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 65536)

            def interrupted_dump(value, stream, **kwargs):
                stream.write('{"schema":')
                stream.flush()
                raise OSError("synthetic write failure")

            with mock.patch.object(TOOL.json, "dump", side_effect=interrupted_dump):
                with self.assertRaisesRegex(OSError, "synthetic write failure"):
                    TOOL.pack(source, output)
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertEqual(set(base.iterdir()), {source, output})

    def test_late_receipt_write_refuses_changed_disk(self):
        for changed in ('source', 'output'):
            with self.subTest(changed=changed), tempfile.TemporaryDirectory() as tmp:
                base = Path(tmp)
                source, output = base / "disk.img", base / "packed"
                source.write_bytes(b"A" * 65536)
                dump = TOOL.json.dump
                def mutate_during_dump(value, stream, **kwargs):
                    dump(value, stream, **kwargs)
                    (source if changed == 'source' else output).write_bytes(b"B" * 66048)
                with mock.patch.object(TOOL.json, "dump", side_effect=mutate_during_dump):
                    with self.assertRaisesRegex(ValueError, "changed"):
                        TOOL.pack(source, output)
                self.assertFalse(Path(str(output) + ".json").exists())
                self.assertFalse(any(p.name.startswith(".pack-receipt-") for p in base.iterdir()))

    def test_existing_receipt_is_never_replaced(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 65536)
            record = Path(str(output) + ".json")
            record.write_bytes(b"previous record")
            with self.assertRaises(FileExistsError):
                TOOL.pack(source, output)
            self.assertEqual(record.read_bytes(), b"previous record")
            self.assertFalse(output.exists())
            self.assertFalse(any(p.name.startswith(".pack-receipt-") for p in base.iterdir()))

    def test_existing_dangling_receipt_link_refuses_before_output_creation(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            record = Path(str(output) + ".json")
            record.symlink_to(base / "missing")
            with self.assertRaises(FileExistsError):
                TOOL.pack(source, output)
            self.assertTrue(record.is_symlink())
            self.assertFalse(output.exists())

    def test_late_receipt_collision_still_does_not_replace_existing_record(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            record = Path(str(output) + ".json")
            dump = TOOL.json.dump

            def concurrent_receipt(value, stream, **kwargs):
                dump(value, stream, **kwargs)
                record.write_bytes(b"concurrent record")

            with mock.patch.object(TOOL.json, "dump", side_effect=concurrent_receipt):
                with self.assertRaises(FileExistsError):
                    TOOL.pack(source, output)
            self.assertEqual(record.read_bytes(), b"concurrent record")
            self.assertFalse(list(base.glob(".pack-receipt-*")))

    def test_replaced_temporary_receipt_is_not_deleted(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            fsync = os.fsync
            decoys = []
            def replace(fd):
                fsync(fd)
                candidates = list(base.glob(".pack-receipt-*"))
                if candidates and not decoys:
                    temporary = candidates[0]
                    temporary.rename(base / "moved-receipt")
                    temporary.write_bytes(b"unrelated replacement")
                    decoys.append(temporary)
            with mock.patch.object(TOOL.os, "fsync", side_effect=replace):
                with self.assertRaisesRegex(ValueError, "temporary receipt changed"):
                    TOOL.pack(source, output)
            self.assertEqual(len(decoys), 1)
            self.assertEqual(decoys[0].read_bytes(), b"unrelated replacement")
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_changed_temporary_receipt_is_not_published(self):
        for change in ('replace', 'rewrite'):
            with self.subTest(change=change), tempfile.TemporaryDirectory() as tmp:
                base = Path(tmp)
                source, output = base / "disk.img", base / "packed"
                source.write_bytes(b"A" * 512)
                fsync = os.fsync
                def mutate(fd):
                    fsync(fd)
                    candidates = list(base.glob(".pack-receipt-*"))
                    if candidates:
                        temporary = candidates[0]
                        if change == 'replace':
                            temporary.unlink()
                        temporary.write_bytes(b'{}')
                with mock.patch.object(TOOL.os, "fsync", side_effect=mutate):
                    with self.assertRaisesRegex(ValueError, "temporary receipt changed"):
                        TOOL.pack(source, output)
                self.assertFalse(Path(str(output) + ".json").exists())
                self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_same_tick_temporary_receipt_rewrite_is_not_published(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            fsync, identity = os.fsync, TOOL.identity
            sealed = []

            def mutate(fd):
                fsync(fd)
                temporary = next(base.glob(".pack-receipt-*"), None)
                if temporary is not None and not sealed:
                    info = os.fstat(fd)
                    sealed.append(identity(info))
                    data = temporary.read_bytes()
                    changed = data.replace(b'"guest_modified": false',
                                           b'"guest_modified": true ', 1)
                    self.assertNotEqual(data, changed)
                    self.assertEqual(len(data), len(changed))
                    temporary.write_bytes(changed)
                    os.utime(temporary, ns=(info.st_atime_ns, info.st_mtime_ns))

            def same_tick(info):
                if sealed and (info.st_dev, info.st_ino) == sealed[0][:2]:
                    return sealed[0]
                return identity(info)

            with mock.patch.object(TOOL.os, "fsync", side_effect=mutate), \
                    mock.patch.object(TOOL, "identity", side_effect=same_tick):
                with self.assertRaisesRegex(ValueError, "receipt changed"):
                    TOOL.pack(source, output)
            self.assertEqual(len(sealed), 1)
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_temporary_receipt_rewrite_during_source_validation_is_not_published(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            fsync, identity, path_stat = os.fsync, TOOL.identity, Path.stat
            sealed = []
            changed = []

            def sync(fd):
                fsync(fd)
                temporary = next(base.glob(".pack-receipt-*"), None)
                if temporary is not None and not sealed:
                    sealed.append((temporary, os.fstat(fd)))

            def mutate(path, *args, **kwargs):
                if path == source and sealed and not changed:
                    temporary, info = sealed[0]
                    data = temporary.read_bytes()
                    replacement = data.replace(b'"guest_modified": false',
                                               b'"guest_modified": true ', 1)
                    self.assertNotEqual(data, replacement)
                    self.assertEqual(len(data), len(replacement))
                    temporary.write_bytes(replacement)
                    os.utime(temporary, ns=(info.st_atime_ns, info.st_mtime_ns))
                    changed.append(True)
                return path_stat(path, *args, **kwargs)

            def same_tick(info):
                if sealed:
                    old = sealed[0][1]
                    if (info.st_dev, info.st_ino) == (old.st_dev, old.st_ino):
                        return identity(old)
                return identity(info)

            with mock.patch.object(TOOL.os, "fsync", side_effect=sync), \
                    mock.patch.object(Path, "stat", mutate), \
                    mock.patch.object(TOOL, "identity", side_effect=same_tick):
                with self.assertRaisesRegex(ValueError, "receipt changed"):
                    TOOL.pack(source, output)
            self.assertEqual(changed, [True])
            self.assertFalse(Path(str(output) + ".json").exists())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_source_lock_spans_receipt_publication(self):
        import fcntl
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            link = os.link
            checked = []

            def publish(*args, **kwargs):
                with source.open("r+b") as writer:
                    with self.assertRaises(BlockingIOError):
                        fcntl.flock(writer, fcntl.LOCK_EX | fcntl.LOCK_NB)
                checked.append(True)
                return link(*args, **kwargs)

            with mock.patch.object(TOOL.os, "link", side_effect=publish):
                TOOL.pack(source, output)
            self.assertEqual(checked, [True])
            with source.open("r+b") as writer:
                fcntl.flock(writer, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.assertTrue(Path(str(output) + ".json").is_file())

    def test_receipt_publication_syncs_directory_while_source_is_locked(self):
        import fcntl
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            record = Path(str(output) + ".json")
            fsync = os.fsync
            synced = []

            def observe(fd):
                if stat.S_ISDIR(os.fstat(fd).st_mode):
                    self.assertEqual(os.fstat(fd).st_ino, base.stat().st_ino)
                    self.assertTrue(output.is_file())
                    self.assertTrue(record.is_file())
                    self.assertFalse(list(base.glob(".pack-receipt-*")))
                    with source.open("r+b") as writer:
                        with self.assertRaises(BlockingIOError):
                            fcntl.flock(writer, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    synced.append(True)
                fsync(fd)

            with mock.patch.object(TOOL.os, "fsync", side_effect=observe):
                result = TOOL.pack(source, output)
            self.assertEqual(synced, [True])
            self.assertEqual(json.loads(record.read_text()), result)

    def test_directory_sync_failure_is_not_reported_as_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            record = Path(str(output) + ".json")
            fsync = os.fsync

            def fail_directory(fd):
                if stat.S_ISDIR(os.fstat(fd).st_mode):
                    raise OSError("synthetic directory sync failure")
                fsync(fd)

            with mock.patch.object(TOOL.os, "fsync", side_effect=fail_directory):
                with self.assertRaisesRegex(OSError, "directory sync failure"):
                    TOOL.pack(source, output)
            # Publication already happened: leave the complete receipt for
            # explicit recovery rather than unlinking a public pathname.
            self.assertEqual(json.loads(record.read_text())["sha256"],
                             hashlib.sha256(output.read_bytes()).hexdigest())
            self.assertFalse(list(base.glob(".pack-receipt-*")))

    def test_mutation_during_directory_sync_is_not_success(self):
        for changed in ('source', 'output', 'receipt'):
            with self.subTest(changed=changed), tempfile.TemporaryDirectory() as tmp:
                base = Path(tmp)
                source, output = base / "disk.img", base / "packed"
                source.write_bytes(b"A" * 512)
                record = Path(str(output) + ".json")
                fsync = os.fsync
                def mutate(fd):
                    fsync(fd)
                    if stat.S_ISDIR(os.fstat(fd).st_mode):
                        target = {'source': source, 'output': output, 'receipt': record}[changed]
                        target.write_bytes(b"changed")
                with mock.patch.object(TOOL.os, "fsync", side_effect=mutate):
                    with self.assertRaisesRegex(ValueError, "changed"):
                        TOOL.pack(source, output)

    def test_same_metadata_receipt_rewrite_during_directory_sync_is_not_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            record = Path(str(output) + ".json")
            fsync, identity = os.fsync, TOOL.identity
            sealed = []

            def mutate(fd):
                fsync(fd)
                if stat.S_ISDIR(os.fstat(fd).st_mode):
                    before = record.stat()
                    sealed.append(identity(before))
                    data = record.read_bytes()
                    changed = data.replace(b'"guest_modified": false',
                                           b'"guest_modified": true ', 1)
                    self.assertNotEqual(data, changed)
                    self.assertEqual(len(data), len(changed))
                    record.write_bytes(changed)
                    os.utime(record, ns=(before.st_atime_ns, before.st_mtime_ns))

            # Model filesystem timestamp granularity deterministically.
            def same_tick(info):
                if sealed and (info.st_dev, info.st_ino) == sealed[0][:2]:
                    return sealed[0]
                return identity(info)

            with mock.patch.object(TOOL.os, "fsync", side_effect=mutate), \
                    mock.patch.object(TOOL, "identity", side_effect=same_tick):
                with self.assertRaisesRegex(ValueError, "receipt changed"):
                    TOOL.pack(source, output)
            self.assertEqual(source.read_bytes(), b"A" * 512)
            self.assertEqual(len(sealed), 1)

    def test_source_change_during_final_receipt_read_is_not_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            record = Path(str(output) + ".json")
            actual_open, actual_fsync = os.open, os.fsync
            synced = False
            changed = []

            def sync(fd):
                nonlocal synced
                actual_fsync(fd)
                if stat.S_ISDIR(os.fstat(fd).st_mode):
                    synced = True

            def open_receipt(path, flags, *args, **kwargs):
                fd = actual_open(path, flags, *args, **kwargs)
                if synced and str(path) == str(record):
                    source.write_bytes(b"B" * 1024)
                    changed.append(True)
                return fd

            with mock.patch.object(TOOL.os, "fsync", side_effect=sync), \
                    mock.patch.object(TOOL.os, "open", side_effect=open_receipt):
                with self.assertRaisesRegex(ValueError, "original source changed"):
                    TOOL.pack(source, output)
            self.assertEqual(changed, [True])

    def test_wrong_directory_sync_descriptor_is_not_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            unrelated = base / "unrelated"
            unrelated.mkdir()
            actual_open = os.open
            def redirect_open(path, flags, *args, **kwargs):
                if Path(path) == base and flags & os.O_DIRECTORY:
                    return actual_open(unrelated, flags, *args, **kwargs)
                return actual_open(path, flags, *args, **kwargs)
            with mock.patch.object(TOOL.os, "open", side_effect=redirect_open):
                with self.assertRaisesRegex(ValueError, "directory"):
                    TOOL.pack(source, output)
            self.assertEqual(source.read_bytes(), b"A" * 512)
            self.assertFalse(list(base.glob(".pack-receipt-*")))

    def test_receipt_rewrite_during_link_is_not_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source, output = base / "disk.img", base / "packed"
            source.write_bytes(b"A" * 512)
            record = Path(str(output) + ".json")
            actual_link = os.link

            def rewrite_then_link(temporary, destination, *args, **kwargs):
                snapshot = os.stat(temporary)
                data = Path(temporary).read_bytes()
                changed = data.replace(b'"guest_modified": false',
                                       b'"guest_modified": true ', 1)
                self.assertNotEqual(data, changed)
                self.assertEqual(len(data), len(changed))
                Path(temporary).write_bytes(changed)
                os.utime(temporary, ns=(snapshot.st_atime_ns, snapshot.st_mtime_ns))
                return actual_link(temporary, destination, *args, **kwargs)

            with mock.patch.object(TOOL.os, "link", side_effect=rewrite_then_link):
                with self.assertRaisesRegex(ValueError, "receipt changed"):
                    TOOL.pack(source, output)
            self.assertEqual(source.read_bytes(), b"A" * 512)
            self.assertTrue(record.is_file())
            self.assertFalse(list(base.glob(".pack-receipt-*")))

    def test_directory_replacement_after_final_file_checks_is_not_success(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "disk.img"
            source.write_bytes(b"A" * 512)
            parent = base / "out"
            parent.mkdir()
            output = parent / "packed"
            actual_fstat, actual_fsync = os.fstat, os.fsync
            source_info = source.stat()
            synced = False
            moved = []

            def sync(fd):
                nonlocal synced
                actual_fsync(fd)
                if stat.S_ISDIR(actual_fstat(fd).st_mode):
                    synced = True

            def swap(fd):
                info = actual_fstat(fd)
                if synced and (info.st_dev, info.st_ino) == (source_info.st_dev, source_info.st_ino) and not moved:
                    parent.rename(base / "preserved")
                    parent.mkdir()
                    moved.append(True)
                return info

            with mock.patch.object(TOOL.os, "fsync", side_effect=sync), \
                    mock.patch.object(TOOL.os, "fstat", side_effect=swap):
                with self.assertRaisesRegex(ValueError, "directory changed"):
                    TOOL.pack(source, output)
            self.assertEqual(moved, [True])
            self.assertFalse(output.exists())
            self.assertTrue((base / "preserved" / "packed.json").is_file())
            self.assertEqual(source.read_bytes(), b"A" * 512)

    def test_unchanged_source_completes(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            source = base / "disk.img"
            data = b"A" * 65536 + b"\0" * 512
            source.write_bytes(data)
            pin = hashlib.sha256(data).hexdigest()
            output = base / "packed"
            receipt = TOOL.pack(source, output, expected=pin)
            self.assertEqual(receipt["original_sha256"], pin)
            self.assertEqual(receipt["sha256"], hashlib.sha256(output.read_bytes()).hexdigest())
            self.assertEqual(source.read_bytes(), data)
            self.assertTrue(Path(str(output) + ".json").is_file())


if __name__ == "__main__":
    unittest.main()
