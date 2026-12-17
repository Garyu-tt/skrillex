#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Opt-in packaging and native-host shell transport tests, never a guest boot.

Runtime tests preserve actual script logic, rewrite only fixed absolute paths
into a temporary directory, and substitute an explicit fake runner. Set
P0_TEST_BUSYBOX to an existing native BusyBox to test its ash/timeout directly;
otherwise a local utility dispatcher exercises the same POSIX shell logic.
No mount, ARM executable, kernel, physical console or network is used.
"""

import gzip
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

try:
    import pty
    import termios
except ImportError:
    pty = termios = None

import test_ram_host_initramfs as BASE

BUILDER = BASE.BUILDER
parse_newc = BASE.parse_newc
# Freeze this input as bytes: gzip.compress defaults/header details differ
# across Python versions, even when its decompressed structural fixture agrees.
V1_GUEST_GZIP = bytes.fromhex(
    "1f8b0800000000000203333037303730348000306d61989a62801d18a2f08c0c8805a63046"
    "665e66090343bdab8f1b132323030c3031d83180798c0e60be0303267060b06080e900d1"
    "ac68b2283413032a2dc030a8c00e1b2061f89f9f9561640203e4344708181a900792608c9"
    "020474f1fd72045454590dd0035c7cdbef0020000")


class InteractivePackaging(unittest.TestCase):
    def test_v1_payload_tree_remains_pinned_and_has_no_console(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            args, pins = BASE.RamHostInitramfs().inputs(root)
            args[3].write_bytes(V1_GUEST_GZIP)
            with mock.patch.object(BUILDER, "FIRMWARE", pins):
                result = BUILDER.build(*args, root / "out")
            # Uncompressed newc is independent of host gzip implementation.
            self.assertEqual(result["archive"]["sha256"],
                             "fc9d0f27c3d6e60e97ce145377009ee9560abd12126fbcacae038dbedb60715c")
            self.assertEqual(result["format_version"], 1)
            self.assertNotIn("interactive_console", result)
            self.assertNotIn("guest-console.sh", result["scripts"])
            self.assertEqual(result["generator"]["sha256"],
                             hashlib.sha256(Path(BUILDER.__file__).read_bytes()).hexdigest())

    def test_opt_in_layouts_reproduce_and_keep_bounds_and_scope(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            args, pins = BASE.RamHostInitramfs().inputs(root)
            with mock.patch.object(BUILDER, "FIRMWARE", pins):
                for layout, mib in (("legacy128", 128), ("profile16", 1536)):
                    with self.subTest(layout=layout):
                        a, b = root / (layout + "-a"), root / (layout + "-b")
                        manifest = BUILDER.build(*args, a, interactive_guest=True, guest_layout=layout)
                        BUILDER.build(*args, b, interactive_guest=True, guest_layout=layout)
                        self.assertEqual({p.name: p.read_bytes() for p in a.iterdir()},
                                         {p.name: p.read_bytes() for p in b.iterdir()})
                        files = {r["name"]: r for r in parse_newc(gzip.decompress((a / BUILDER.RAW_NAME).read_bytes()))}
                        self.assertEqual(manifest["sample"]["guest_mib"], mib)
                        self.assertEqual(manifest["sample"]["profile16"], layout == "profile16")
                        self.assertEqual(manifest["sample"]["retired_limit"], 3200000000)
                        self.assertEqual(manifest["sample"]["max_calls"], 440000)
                        self.assertEqual(manifest["sample"]["timeout_seconds"], 600)
                        self.assertEqual(manifest["sample"]["automatic_runs"], 1)
                        self.assertEqual(manifest["sample"]["disks"], [])
                        self.assertFalse(manifest["scope"]["guest_shell_verified"])
                        self.assertFalse(manifest["scope"]["physical_execution_verified"])
                        for name in BUILDER.INTERACTIVE_SCRIPTS:
                            self.assertEqual(files["p0/" + name]["mode"], 0o100755)
                        self.assertIn(("P0_LAYOUT=" + layout + "\n").encode(), files["p0/run-sample.sh"]["data"])
                        self.assertNotIn(b"@GUEST_LAYOUT@", files["p0/run-sample.sh"]["data"])
                        for unchanged in ("init", "usb-setup.sh"):
                            path = unchanged if unchanged == "init" else "p0/" + unchanged
                            self.assertEqual(files[path]["data"], (BUILDER.HERE / "ram_host" / unchanged).read_bytes())
                default = BUILDER.build(*args, root / "default-v2", interactive_guest=True)
                self.assertEqual(default["sample"]["guest_layout"], "legacy128")

    def test_invalid_selection_refuses_before_creating_output(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            args, pins = BASE.RamHostInitramfs().inputs(root)
            with mock.patch.object(BUILDER, "FIRMWARE", pins):
                for options in ({"guest_layout": "legacy128"}, {"guest_layout": "profile16"},
                                {"interactive_guest": True, "guest_layout": "anything"},
                                {"interactive_guest": 1}):
                    with self.subTest(options=options), self.assertRaises(ValueError):
                        BUILDER.build(*args, root / "absent", **options)
                    self.assertFalse((root / "absent").exists())


@unittest.skipUnless(sys.platform.startswith("linux") and pty and termios and shutil.which("sh"),
                     "Linux /proc, PTY and POSIX shell required")
class InteractiveRuntime(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="p0-console-test-")
        self.root = Path(self.temporary.name)
        self.p0, self.run = self.root / "p0", self.root / "run"
        self.p0.mkdir()
        self.run.mkdir()
        self.d = self.run / "guest-v2"
        self.procs, self.fds, self.consoles = [], [], []
        self.busybox = self.p0 / "busybox"
        native = os.environ.get("P0_TEST_BUSYBOX") or shutil.which("busybox")
        if native:
            self.busybox.symlink_to(Path(native).resolve(strict=True))
        else:
            # Explicit native utility harness, not a packaged ARM BusyBox claim.
            self.busybox.write_text("#!/bin/sh\nexec \"$@\"\n")
            self.busybox.chmod(0o755)
        self.render("legacy128")

    def render(self, layout):
        for source in (BUILDER.HERE / "ram_host/v2").glob("*.sh"):
            text = source.read_text().replace("/run/p0", str(self.run)).replace("/p0/", str(self.p0) + "/")
            text = text.replace("@GUEST_LAYOUT@", layout)
            (self.p0 / source.name).write_text(text)
            (self.p0 / source.name).chmod(0o755)

    def tearDown(self):
        # Stop only processes created by this harness, never a global name match.
        state = self.d / "runner-state"
        if state.exists():
            try:
                pid, started = state.read_text().split()
                if self.starttime(int(pid)) == started:
                    os.kill(int(pid), signal.SIGTERM)
            except (OSError, ValueError):
                pass
        for proc in reversed(self.procs):
            if proc.poll() is None:
                proc.terminate()
            try:
                proc.wait(timeout=4)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=2)
        for fd in self.fds:
            os.close(fd)
        self.temporary.cleanup()

    @staticmethod
    def starttime(pid):
        return Path(f"/proc/{pid}/stat").read_text().rsplit(") ", 1)[1].split()[19]

    def wait_for(self, predicate, description, timeout=4):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            time.sleep(0.01)
        self.fail(description)

    def shell(self, name, data=b"", bounded=False):
        command = [str(self.busybox), "sh", str(self.p0 / name)]
        if bounded:
            command = [str(self.busybox), "timeout", "-s", "TERM", "-k", "1", "2"] + command
        return subprocess.run(command, input=data, capture_output=True, timeout=5)

    def live_fixture(self):
        self.d.mkdir()
        os.mkfifo(self.d / "input")
        keeper = os.open(self.d / "input", os.O_RDWR | os.O_NONBLOCK)
        self.fds.append(keeper)
        holder = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        self.procs.append(holder)
        (self.d / "runner-state").write_text(f"{holder.pid} {self.starttime(holder.pid)}\n")
        (self.d / "serial.log").write_bytes(b"")
        return holder, keeper

    def fifo_empty(self, fd):
        try:
            return os.read(fd, 65536) == b""
        except BlockingIOError:
            return True

    def start_sample(self, body=None, layout="legacy128"):
        self.render(layout)
        if body is None:
            body = ("print('GUEST:ready', flush=True)\n"
                    "for line in sys.stdin:\n"
                    "    print('GUEST:reply:' + line.rstrip('\\n'), flush=True)\n"
                    "    if line == 'exit\\n': break\n"
                    "sys.exit(3)\n")
        runner = self.p0 / "ld16-fixed-replay"
        runner.write_text(f"#!{sys.executable}\nimport sys,json,time,pathlib\n"
                          f"pathlib.Path({str(self.root / 'argv.json')!r}).write_text(json.dumps(sys.argv[1:]))\n"
                          "print('RUNNER-STDERR-ONLY', file=sys.stderr, flush=True)\n" + body)
        runner.chmod(0o755)
        with (self.root / "sample.out").open("wb") as out, (self.root / "sample.err").open("wb") as err:
            proc = subprocess.Popen([str(self.busybox), "sh", str(self.p0 / "run-sample.sh")], stdout=out, stderr=err)
        self.procs.append(proc)
        self.wait_for(lambda: (self.d / "serial.log").exists() and b"GUEST:ready" in (self.d / "serial.log").read_bytes(), "runner never became ready")
        self.wait_for(lambda: (self.d / "runner-state").exists(), "missing live process state")
        return proc

    def console(self):
        master, slave = pty.openpty()
        self.fds.extend((master, slave))
        original = termios.tcgetattr(slave)
        prefix = self.root / ("console-" + str(len(self.consoles)))
        outpath, errpath = prefix.with_suffix(".out"), prefix.with_suffix(".err")
        with outpath.open("wb") as out, errpath.open("wb") as err:
            proc = subprocess.Popen([str(self.busybox), "sh", str(self.p0 / "guest-console.sh")], stdin=slave, stdout=out, stderr=err)
        self.procs.append(proc)
        result = (proc, master, slave, original, outpath, errpath)
        self.consoles.append(result)
        self.wait_for(lambda: b"Input delivery" in errpath.read_bytes() or proc.poll() is not None, "console did not attach")
        return result

    def test_sender_live_identity_and_refusals_preserve_fifo(self):
        holder, keeper = self.live_fixture()
        line = b"literal ; $(touch should-not-exist) \\ backslash\n"
        sent = self.shell("guest-send.sh", line)
        self.assertEqual(sent.returncode, 0, sent.stderr)
        self.assertEqual(os.read(keeper, 65536), line)
        self.assertEqual(sent.stdout, b"")
        state = self.d / "runner-state"
        original = state.read_bytes()
        for invalid in (f"{holder.pid} 0\n", "-1 0\n", f"{holder.pid} {self.starttime(holder.pid)} extra\n"):
            state.write_text(invalid)
            self.assertEqual(self.shell("guest-send.sh", b"rejected\n").returncode, 3)
            self.assertTrue(self.fifo_empty(keeper))
        state.write_bytes(original)
        self.assertEqual(self.shell("guest-send.sh", b"x" * 513 + b"\n").returncode, 2)
        (self.d / "raw-status").write_text("3\n")
        self.assertEqual(self.shell("guest-send.sh", b"after exit\n").returncode, 3)
        (self.d / "raw-status").unlink()
        holder.terminate()
        holder.wait(timeout=2)
        self.assertEqual(self.shell("guest-send.sh", b"dead\n").returncode, 3)
        self.assertTrue(self.fifo_empty(keeper))

    def test_full_fifo_sender_is_bounded_without_consuming_old_bytes(self):
        _holder, keeper = self.live_fixture()
        count = 0
        while True:
            try:
                count += os.write(keeper, b"x" * 4096)
            except BlockingIOError:
                break
        started = time.monotonic()
        result = self.shell("guest-send.sh", b"not queued\n", bounded=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertLess(time.monotonic() - started, 4.5)
        self.assertEqual(os.read(keeper, count + 32), b"x" * count)

    def test_sample_real_argv_bounds_receipts_and_second_start_refusal(self):
        for layout, mib in (("legacy128", "128"), ("profile16", "1536")):
            with self.subTest(layout=layout):
                if self.d.exists():
                    shutil.rmtree(self.d)  # Test fixture only; production never reuses it.
                proc = self.start_sample(layout=layout)
                # The guest can exit before the sender's final liveness check;
                # code 3 deliberately reports uncertain delivery in that race.
                self.assertIn(self.shell("guest-send.sh", b"exit\n").returncode, (0, 3))
                self.assertEqual(proc.wait(timeout=4), 0)
                argv = json.loads((self.root / "argv.json").read_text())
                self.assertEqual(argv[2:5], [mib, "3200000000", "native"])
                self.assertEqual("--profile16" in argv, layout == "profile16")
                self.assertIn("--max-calls=440000", argv)
                self.assertIn("--serial-stdin", argv)
                command = shlex.split((self.d / "command.txt").read_text())
                self.assertEqual(command[1:7], ["timeout", "-s", "TERM", "-k", "5", "600"])
                self.assertEqual(command[8:], argv)
                self.assertEqual((self.d / "raw-status").read_bytes(), b"3\n")
                self.assertEqual((self.d / "runner.log").read_bytes(), b"RUNNER-STDERR-ONLY\n")
                self.assertNotIn(b"RUNNER-STDERR", (self.d / "serial.log").read_bytes())
                self.assertGreaterEqual(float((self.d / "end").read_text().split()[0]), float((self.d / "start").read_text().split()[0]))
                before = {p.name: p.read_bytes() for p in self.d.iterdir() if p.is_file()}
                self.assertEqual(self.shell("run-sample.sh").returncode, 2)
                self.assertEqual(before, {p.name: p.read_bytes() for p in self.d.iterdir() if p.is_file()})

    def test_console_escape_eof_restore_echo_and_do_not_restart_or_kill_guest(self):
        sample = self.start_sample()
        pid = (self.d / "runner-pid").read_bytes()
        for terminator in (b"~.\n", b"\x04"):
            proc, master, slave, original, out, err = self.console()
            self.assertIsNone(proc.poll(), err.read_bytes())
            self.assertFalse(termios.tcgetattr(slave)[3] & termios.ECHO)
            os.write(master, b"hello\n")
            self.wait_for(lambda: b"GUEST:reply:hello\n" in out.read_bytes(), "guest reply not forwarded")
            os.set_blocking(master, False)
            with self.assertRaises(BlockingIOError):
                os.read(master, 1024)  # No host terminal input echo.
            os.write(master, terminator + b"must-not-become-a-host-command\n")
            self.assertEqual(proc.wait(timeout=4), 0)
            self.assertEqual(termios.tcgetattr(slave), original)
            self.assertIsNone(sample.poll())
            self.assertEqual((self.d / "runner-pid").read_bytes(), pid)
            self.assertFalse((self.d / "console-lock").exists())
            os.set_blocking(slave, False)
            with self.assertRaises(BlockingIOError):
                os.read(slave, 1024)  # Queued guest input must not reach host sh.
            self.assertNotIn(b"HOST", out.read_bytes())
            self.assertNotIn(b"GUEST:reply:~.", (self.d / "serial.log").read_bytes())

    def test_guest_exit_wakes_idle_read_and_drains_final_stdout(self):
        marker = self.root / "finish"
        body = ("print('GUEST:ready', flush=True)\n"
                f"while not pathlib.Path({str(marker)!r}).exists(): time.sleep(0.01)\n"
                "print('GUEST:final-before-exit', flush=True)\nsys.exit(7)\n")
        sample = self.start_sample(body)
        proc, master, slave, original, out, err = self.console()
        os.write(master, b"unfinished-guest-command")
        marker.write_bytes(b"finish")
        self.assertEqual(sample.wait(timeout=4), 0)
        self.assertEqual(proc.wait(timeout=4), 0)
        self.assertEqual(out.read_bytes(), (self.d / "serial.log").read_bytes())
        self.assertIn(b"GUEST:final-before-exit", out.read_bytes())
        self.assertIn(b"raw status 7", err.read_bytes())
        self.assertEqual(termios.tcgetattr(slave), original)
        self.assertFalse((self.d / "console-lock").exists())
        os.set_blocking(slave, False)
        os.write(master, b"\n")
        self.assertEqual(os.read(slave, 1024), b"\n")
        stopped = self.shell("guest-console.sh", b"must not send\n")
        self.assertEqual(stopped.returncode, 3)
        self.assertEqual(stopped.stdout, out.read_bytes())

    def test_console_rejects_pipe_and_second_attacher(self):
        self.start_sample()
        self.assertEqual(self.shell("guest-console.sh", b"pipe input\n").returncode, 2)
        first = self.console()
        second = self.console()
        self.assertEqual(second[0].wait(timeout=3), 2)
        self.assertIn(b"already attached", second[5].read_bytes())
        self.assertIsNone(first[0].poll())
        os.write(first[1], b"~.\n")
        self.assertEqual(first[0].wait(timeout=4), 0)


if __name__ == "__main__":
    unittest.main()
