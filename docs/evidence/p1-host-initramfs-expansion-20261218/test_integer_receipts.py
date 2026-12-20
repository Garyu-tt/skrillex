import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent
REPO = ROOT.parents[2]

class ExactIntegerReceipts(unittest.TestCase):
    def test_unsealed_raw_artifact_rejected_and_manifest_order_irrelevant(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            packet = repo / ROOT.relative_to(REPO)
            shutil.copytree(ROOT, packet)
            for pin in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                path = Path(pin["path"])
                dest = repo / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(REPO / path, dest)
            manifest_path = packet / "MANIFEST.json"
            manifest = json.loads(manifest_path.read_bytes())
            manifest["files"].reverse()
            manifest_path.write_text(json.dumps(manifest, indent=1))
            for flags in ([], ["-O"]):
                command = [sys.executable, *flags, str(packet / "verify_saved_evidence.py")]
                result = subprocess.run(command, capture_output=True, timeout=20)
                self.assertEqual(result.returncode, 0, result.stderr.decode())
                for name in ("raw/v2/unsealed.json", "independent/unsealed.json"):
                    extra = packet / name
                    extra.write_text("{}")
                    try:
                        result = subprocess.run(command, capture_output=True, timeout=20)
                        self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                        self.assertIn(b"unsealed evidence entry", result.stderr)
                    finally:
                        extra.unlink()

    def test_resealed_qualified_test_source_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            packet = repo / ROOT.relative_to(REPO)
            shutil.copytree(ROOT, packet)
            pin_path = packet / "raw/v2/source-pins.json"
            pins = json.loads(pin_path.read_bytes())
            for entry in pins:
                path = Path(entry["path"])
                dest = repo / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                data = (REPO / path).read_bytes()
                if path.name == "test_stock_initramfs.py":
                    data += b"\n# substituted control suite\n"
                    entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                dest.write_bytes(data)
            data = json.dumps(pins).encode()
            pin_path.write_bytes(data)
            manifest_path = packet / "MANIFEST.json"
            manifest = json.loads(manifest_path.read_bytes())
            entry = next(x for x in manifest["files"] if x["path"] == "raw/v2/source-pins.json")
            entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            for flags in ([], ["-O"]):
                result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                        capture_output=True, timeout=20)
                self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                self.assertIn(b"historical source pin", result.stderr)

    def test_resealed_original_fifo_source_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            packet = repo / ROOT.relative_to(REPO)
            shutil.copytree(ROOT, packet)
            for pin in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                path = Path(pin["path"])
                dest = repo / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(REPO / path, dest)
            manifest_path = packet / "MANIFEST.json"
            manifest = json.loads(manifest_path.read_bytes())

            def reseal(name, data):
                (packet / name).write_bytes(data)
                identity = {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
                next(row for row in manifest["files"] if row["path"] == name).update(identity)
                return identity

            name = "raw/v1/tools/linux/prepare_stock_initramfs.py"
            identity = reseal(name, (packet / name).read_bytes() + b"\n# different historical source\n")
            bad_name = "independent/fifo-negative.json"
            bad = json.loads((packet / bad_name).read_bytes())
            bad["source_sha256"] = identity["sha256"]
            bad_identity = reseal(bad_name, json.dumps(bad).encode())
            review_name = "independent/review.json"
            review = json.loads((packet / review_name).read_bytes())
            review["source_before_sha256"] = identity["sha256"]
            review["receipts"]["fifo-negative.json"] = bad_identity
            reseal(review_name, json.dumps(review).encode())
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            for flags in ([], ["-O"]):
                result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                        capture_output=True, timeout=20)
                self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                self.assertIn(b"historical original source", result.stderr)

    def test_resealed_plausible_command_timing_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            packet = repo / ROOT.relative_to(REPO)
            shutil.copytree(ROOT, packet)
            for pin in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                path = Path(pin["path"])
                dest = repo / path
                dest.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(REPO / path, dest)
            name = "raw/v2/qualification.json"
            path = packet / name
            commands = json.loads(path.read_bytes())
            next(row for row in commands if row["name"] == "stock-expand")["seconds"] = 3600
            data = json.dumps(commands).encode()
            path.write_bytes(data)
            manifest_path = packet / "MANIFEST.json"
            manifest = json.loads(manifest_path.read_bytes())
            next(row for row in manifest["files"] if row["path"] == name).update(
                bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            manifest_path.write_text(json.dumps(manifest))
            for flags in ([], ["-O"]):
                result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                        capture_output=True, timeout=20)
                self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                self.assertIn(b"historical artifact inventory", result.stderr)

    def test_numeric_lookalikes_rejected(self):
        for name, key, value in (
            ("raw/v2/qualification.json", "returncode", False),
            ("raw/v2/qualification.json", "returncode", 0.0),
            ("independent/fifo-corrected.json", "exit_code", 2.0),
            ("raw/v2/stock-output-01/manifest.json", "gzip_members", True),
        ):
            with self.subTest(name=name, key=key, value=value), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    path = Path(entry["path"])
                    dest = repo / path
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, dest)
                target = packet / name
                receipt = json.loads(target.read_bytes())
                row = receipt[0] if isinstance(receipt, list) else receipt
                row[key] = value
                data = json.dumps(receipt).encode()
                target.write_bytes(data)
                manifest_path = packet / "MANIFEST.json"
                manifest = json.loads(manifest_path.read_bytes())
                entry = next(x for x in manifest["files"] if x["path"] == name)
                entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")], capture_output=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertIn(b"integer", result.stderr)

    def test_manifest_scope_fields_rejected(self):
        for case in ("manifest", "file", "source_pin"):
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                pins = json.loads((ROOT / "raw/v2/source-pins.json").read_bytes())
                for entry in pins:
                    path = Path(entry["path"])
                    dest = repo / path
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, dest)
                path = packet / "MANIFEST.json"
                manifest = json.loads(path.read_bytes())
                if case == "manifest":
                    manifest["physical_execution"] = True
                elif case == "file":
                    manifest["files"][0]["physical_execution"] = True
                else:
                    pins[0]["physical_execution"] = True
                    data = json.dumps(pins).encode()
                    (packet / "raw/v2/source-pins.json").write_bytes(data)
                    row = next(x for x in manifest["files"] if x["path"] == "raw/v2/source-pins.json")
                    row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                path.write_text(json.dumps(manifest), encoding="utf-8")
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                            capture_output=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertIn(b"inventory fields", result.stderr)

    def test_command_and_output_scope_fields_rejected(self):
        for version in (1, 2):
            for case in ("command", "output", "archive", "zlib"):
                with self.subTest(version=version, case=case), tempfile.TemporaryDirectory() as tmp:
                    repo = Path(tmp)
                    packet = repo / ROOT.relative_to(REPO)
                    shutil.copytree(ROOT, packet)
                    for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                        path = Path(entry["path"])
                        dest = repo / path
                        dest.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(REPO / path, dest)
                    name = f"raw/v{version}/" + (
                        "qualification.json" if case == "command" else "stock-output-01/manifest.json")
                    target = packet / name
                    receipt = json.loads(target.read_bytes())
                    if case == "command":
                        receipt[0]["physical_execution"] = True
                    elif case == "archive":
                        receipt["cpio_archives"][0]["physical_execution"] = True
                    elif case == "output":
                        receipt["physical_gpu_qualified"] = True
                    else:
                        receipt["zlib_runtime"] = "unverified"
                    data = json.dumps(receipt).encode()
                    target.write_bytes(data)
                    manifest_path = packet / "MANIFEST.json"
                    manifest = json.loads(manifest_path.read_bytes())
                    row = next(x for x in manifest["files"] if x["path"] == name)
                    row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
                    for flags in ([], ["-O"]):
                        result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                                capture_output=True, timeout=20)
                        self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                        self.assertIn(b"receipt scope", result.stderr)

    def test_symlinked_artifacts_and_source_pins_refused(self):
        for name in ("raw/v1/controls.stdout", "raw/v2", "MANIFEST.json",
                     "tools/linux/prepare_stock_initramfs.py"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    path = Path(entry["path"])
                    dest = repo / path
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, dest)
                target = (repo if name.startswith("tools/") else packet) / name
                actual = target.with_name(target.name + ".alias")
                target.rename(actual)
                target.symlink_to(actual.name, target_is_directory=actual.is_dir())
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                            capture_output=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertIn(b"regular non-redirected file", result.stderr)

    def test_independent_receipt_scope_rejected(self):
        for name in ("raw/v1/independent-gzip.json", "independent/fifo-negative.json",
                     "independent/fifo-corrected.json", "independent/review.json"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    path = Path(entry["path"])
                    dest = repo / path
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, dest)
                manifest_path = packet / "MANIFEST.json"
                manifest = json.loads(manifest_path.read_bytes())

                def reseal(name, value):
                    data = json.dumps(value).encode()
                    (packet / name).write_bytes(data)
                    row = next(x for x in manifest["files"] if x["path"] == name)
                    row.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}

                value = json.loads((packet / name).read_bytes())
                if name == "independent/review.json":
                    value["receipts"]["fifo-negative.json"]["physical_execution"] = True
                else:
                    value["physical_execution"] = True
                identity = reseal(name, value)
                if "/fifo-" in name:
                    review_name = "independent/review.json"
                    review = json.loads((packet / review_name).read_bytes())
                    review["receipts"][Path(name).name] = identity
                    reseal(review_name, review)
                manifest_path.write_text(json.dumps(manifest))
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")],
                                            capture_output=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertIn(b"receipt scope", result.stderr)

    def test_byte_count_types_rejected(self):
        cases = [
            ("MANIFEST.json", "files", "raw/v1/controls.stdout", "bytes", False),
            ("MANIFEST.json", "files", "raw/v1/qualification.json", "bytes", 1380.0),
            ("raw/v2/qualification.json", None, "controls", "stdout_bytes", False),
            ("raw/v2/source-pins.json", None, "tools/linux/prepare_stock_initramfs.py", "bytes", "float"),
        ]
        for name, container, identity, key, value in cases:
            with self.subTest(name=name, key=key, value=value), tempfile.TemporaryDirectory() as tmp:
                repo = Path(tmp)
                packet = repo / ROOT.relative_to(REPO)
                shutil.copytree(ROOT, packet)
                for entry in json.loads((ROOT / "raw/v2/source-pins.json").read_bytes()):
                    path = Path(entry["path"])
                    dest = repo / path
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(REPO / path, dest)
                target = packet / name
                receipt = json.loads(target.read_bytes())
                rows = receipt[container] if container else receipt
                row = next(x for x in rows if x.get("path", x.get("name")) == identity)
                row[key] = float(row[key]) if value == "float" else value
                data = json.dumps(receipt).encode()
                target.write_bytes(data)
                if name != "MANIFEST.json":
                    manifest_path = packet / "MANIFEST.json"
                    manifest = json.loads(manifest_path.read_bytes())
                    entry = next(x for x in manifest["files"] if x["path"] == name)
                    entry.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
                    manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
                for flags in ([], ["-O"]):
                    result = subprocess.run([sys.executable, *flags, str(packet / "verify_saved_evidence.py")], capture_output=True, timeout=20)
                    self.assertNotEqual(result.returncode, 0, result.stdout.decode())
                    self.assertIn(b"integer", result.stderr)

if __name__ == "__main__":
    unittest.main()
