from pathlib import Path
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
PACKET = Path("docs/evidence/p1-host-initramfs-expansion-20261218")
SOURCES = ("tools/linux/prepare_stock_initramfs.py",
           "tests/test_stock_initramfs.py")


class EvidenceInventory(unittest.TestCase):
    def fixture(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        shutil.copytree(REPO / PACKET, root / PACKET)
        for rel in SOURCES:
            dest = root / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(REPO / rel, dest)
        return root

    def verify(self, root, optimized):
        args = [sys.executable] + (["-O"] if optimized else [])
        args.append(str(root / PACKET / "verify_saved_evidence.py"))
        return subprocess.run(args, capture_output=True, text=True, timeout=15)

    def test_valid_packet(self):
        for optimized in (False, True):
            with self.subTest(optimized=optimized):
                result = self.verify(self.fixture(), optimized)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(json.loads(result.stdout)["sealed_artifacts"], 19)

    def test_inventory_refusals(self):
        for optimized in (False, True):
            for fault in ("empty", "duplicate", "omitted", "schema",
                          "bool-size", "float-size", "source-omitted"):
                with self.subTest(optimized=optimized, fault=fault):
                    root = self.fixture()
                    packet = root / PACKET
                    path = packet / "MANIFEST.json"
                    manifest = json.loads(path.read_text())
                    if fault == "empty":
                        manifest["files"] = []
                    elif fault == "duplicate":
                        manifest["files"].append(manifest["files"][0])
                    elif fault == "omitted":
                        manifest["files"] = [
                            e for e in manifest["files"]
                            if e["path"] != "independent/review.json"]
                    elif fault == "schema":
                        manifest["schema"] = "unrelated"
                    elif fault == "bool-size":
                        next(e for e in manifest["files"] if e["bytes"] == 0)["bytes"] = False
                    elif fault == "float-size":
                        manifest["files"][0]["bytes"] = float(manifest["files"][0]["bytes"])
                    elif fault == "source-omitted":
                        pins = packet / "raw/v2/source-pins.json"
                        pins.write_text(json.dumps(json.loads(pins.read_text())[:1]))
                        entry = next(e for e in manifest["files"]
                                     if e["path"] == "raw/v2/source-pins.json")
                        entry["bytes"] = pins.stat().st_size
                        entry["sha256"] = hashlib.sha256(pins.read_bytes()).hexdigest()
                    path.write_text(json.dumps(manifest))
                    result = self.verify(root, optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"passed": true', result.stdout)


    def test_receipt_inventory_refusals(self):
        for optimized in (False, True):
            for fault in ("empty", "missing", "duplicate", "bool-returncode",
                          "duplicate-json-key"):
                with self.subTest(optimized=optimized, fault=fault):
                    root = self.fixture()
                    packet = root / PACKET
                    manifest_path = packet / "MANIFEST.json"
                    manifest = json.loads(manifest_path.read_text())
                    path = packet / "raw/v2/qualification.json"
                    receipts = json.loads(path.read_text())
                    if fault == "empty":
                        receipts = []
                    elif fault == "missing":
                        receipts.pop()
                    elif fault == "duplicate":
                        receipts[1] = receipts[0]
                    elif fault == "bool-returncode":
                        receipts[0]["returncode"] = False
                    data = json.dumps(receipts)
                    if fault == "duplicate-json-key":
                        data = data.replace('"returncode": 0', '"returncode": 1, "returncode": 0', 1)
                    path.write_text(data)
                    entry = next(e for e in manifest["files"]
                                 if e["path"] == "raw/v2/qualification.json")
                    entry["bytes"] = path.stat().st_size
                    entry["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
                    manifest_path.write_text(json.dumps(manifest))
                    result = self.verify(root, optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"passed": true', result.stdout)

    def test_receipt_scalar_types(self):
        cases = (
            ("raw/v2/qualification.json", "stdout_bytes", False),
            ("raw/v2/qualification.json", "returncode", 0.0),
            ("raw/v2/stock-output-01/manifest.json", "gzip_members", True),
            ("raw/v2/stock-output-01/manifest.json", "saved_output_verified", "false"),
            ("raw/v2/stock-output-01/manifest.json", "physical_execution", 0),
            ("raw/v2/stock-output-01/manifest.json", "input_bytes", 19657493.0),
            ("independent/fifo-corrected.json", "exit_code", 2.0),
            ("independent/fifo-negative.json", "timed_out", 1),
            ("raw/v2/stock-output-01/manifest.json", "unused", float("inf")),
        )
        for optimized in (False, True):
            for name, key, value in cases:
                with self.subTest(optimized=optimized, name=name, key=key):
                    root = self.fixture()
                    packet = root / PACKET
                    path = packet / name
                    data = json.loads(path.read_text())
                    row = data[0] if isinstance(data, list) else data
                    row[key] = value
                    path.write_text(json.dumps(data))
                    manifest_path = packet / "MANIFEST.json"
                    manifest = json.loads(manifest_path.read_text())
                    entry = next(e for e in manifest["files"] if e["path"] == name)
                    entry.update(bytes=path.stat().st_size,
                                 sha256=hashlib.sha256(path.read_bytes()).hexdigest())
                    manifest_path.write_text(json.dumps(manifest))
                    result = self.verify(root, optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"passed": true', result.stdout)

    def test_matching_but_wrong_archive_receipts(self):
        for optimized in (False, True):
            for fault in ("empty", "missing", "reordered", "wrong-hash",
                          "float-size", "wrong-count", "sequence-hash"):
                with self.subTest(optimized=optimized, fault=fault):
                    root = self.fixture()
                    packet = root / PACKET
                    manifest_path = packet / "MANIFEST.json"
                    manifest = json.loads(manifest_path.read_text())
                    for version in (1, 2):
                        name = f"raw/v{version}/stock-output-01/manifest.json"
                        path = packet / name
                        receipt = json.loads(path.read_text())
                        archives = receipt["cpio_archives"]
                        if fault == "empty":
                            archives.clear()
                        elif fault == "missing":
                            archives.pop()
                        elif fault == "reordered":
                            archives.reverse()
                        elif fault == "wrong-hash":
                            archives[0]["sha256"] = "0" * 64
                        elif fault == "float-size":
                            archives[0]["bytes"] = float(archives[0]["bytes"])
                        elif fault == "wrong-count":
                            archives[0]["entries_including_trailer"] += 1
                        elif fault == "sequence-hash":
                            receipt["archive_sequence_sha256"] = "0" * 64
                        path.write_text(json.dumps(receipt))
                        entry = next(e for e in manifest["files"] if e["path"] == name)
                        entry.update(bytes=path.stat().st_size,
                                     sha256=hashlib.sha256(path.read_bytes()).hexdigest())
                    manifest_path.write_text(json.dumps(manifest))
                    result = self.verify(root, optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"passed": true', result.stdout)


    def test_rehashed_stdout_must_match_output_receipt(self):
        for optimized in (False, True):
            for fault in ("wrong-hash", "float-size", "bool-members", "missing", "extra"):
                with self.subTest(optimized=optimized, fault=fault):
                    root = self.fixture()
                    packet = root / PACKET
                    prefix = "raw/v2/"
                    name = prefix + "stock-expand.stdout"
                    path = packet / name
                    summary = json.loads(path.read_text())
                    if fault == "wrong-hash":
                        summary["output_sha256"] = "0" * 64
                    elif fault == "float-size":
                        summary["output_bytes"] = float(summary["output_bytes"])
                    elif fault == "bool-members":
                        summary["gzip_members"] = True
                    elif fault == "missing":
                        summary.pop("saved_output_verified")
                    elif fault == "extra":
                        summary["unexpected"] = 0
                    path.write_text(json.dumps(summary))
                    receipt_name = prefix + "qualification.json"
                    receipt_path = packet / receipt_name
                    receipts = json.loads(receipt_path.read_text())
                    command = next(c for c in receipts if c["name"] == "stock-expand")
                    command.update(stdout_bytes=path.stat().st_size,
                                   stdout_sha256=hashlib.sha256(path.read_bytes()).hexdigest())
                    receipt_path.write_text(json.dumps(receipts))
                    manifest_path = packet / "MANIFEST.json"
                    manifest = json.loads(manifest_path.read_text())
                    for entry in manifest["files"]:
                        if entry["path"] in (name, receipt_name):
                            file = packet / entry["path"]
                            entry.update(bytes=file.stat().st_size,
                                         sha256=hashlib.sha256(file.read_bytes()).hexdigest())
                    manifest_path.write_text(json.dumps(manifest))
                    result = self.verify(root, optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"passed": true', result.stdout)


    def test_packet_and_source_symlinks_are_refused(self):
        for optimized in (False, True):
            for rel in (PACKET / "MANIFEST.json",
                        PACKET / "raw/v2/stock-expand.stdout",
                        Path(SOURCES[0])):
                with self.subTest(optimized=optimized, rel=rel):
                    root = self.fixture()
                    path = root / rel
                    original = path.with_name(path.name + ".original")
                    path.rename(original)
                    path.symlink_to(original.name)
                    result = self.verify(root, optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertIn("regular non-symlink", result.stderr)


    def test_rehashed_control_log_requires_exact_successful_tests(self):
        for optimized in (False, True):
            for fault in ("false-ok", "missing-test", "duplicate-test", "failed-test"):
                with self.subTest(optimized=optimized, fault=fault):
                    root = self.fixture()
                    packet = root / PACKET
                    log = packet / "raw/v2/controls.stderr"
                    content = log.read_text()
                    lines = content.splitlines()
                    if fault == "false-ok":
                        content = content.replace("\nOK\n", "\nNOT OK\n")
                    elif fault == "missing-test":
                        content = "\n".join(lines[1:]) + "\n"
                    elif fault == "duplicate-test":
                        lines[0] = lines[1]
                        content = "\n".join(lines) + "\n"
                    else:
                        content = content.replace(" ... ok", " ... FAIL", 1)
                    log.write_text(content)
                    qualification = packet / "raw/v2/qualification.json"
                    receipts = json.loads(qualification.read_text())
                    receipt = next(r for r in receipts if r["name"] == "controls")
                    receipt["stderr_bytes"] = log.stat().st_size
                    receipt["stderr_sha256"] = hashlib.sha256(log.read_bytes()).hexdigest()
                    qualification.write_text(json.dumps(receipts))
                    manifest_path = packet / "MANIFEST.json"
                    manifest = json.loads(manifest_path.read_text())
                    for path in (log, qualification):
                        entry = next(e for e in manifest["files"] if e["path"] == path.relative_to(packet).as_posix())
                        entry["bytes"] = path.stat().st_size
                        entry["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
                    manifest_path.write_text(json.dumps(manifest))
                    result = self.verify(root, optimized)
                    self.assertNotEqual(result.returncode, 0, result.stdout)
                    self.assertNotIn('"passed": true', result.stdout)

if __name__ == "__main__":
    unittest.main()
