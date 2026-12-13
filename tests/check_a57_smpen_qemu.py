# SPDX-License-Identifier: GPL-3.0-or-later
"""Standalone full-system QEMU Cortex-A57 register diagnostic; no hardware I/O."""
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parent
BASE = 0xB0200000
STOP = 0x504F5453


def qmp(stream, command, arguments=None):
    message = {"execute": command}
    if arguments:
        message["arguments"] = arguments
    stream.write(json.dumps(message).encode() + b"\n")
    stream.flush()
    while True:
        reply = stream.readline()
        if not reply:
            raise RuntimeError("QMP disconnected")
        value = json.loads(reply)
        if "error" in value:
            raise RuntimeError(value["error"])
        if "return" in value:
            return value["return"]


def main():
    with tempfile.TemporaryDirectory(prefix="skr-smpen-") as work:
        tmp = Path(work)
        elf, image = tmp / "probe.elf", tmp / "probe.bin"
        subprocess.run([os.environ.get("CROSS_CC", "aarch64-linux-gnu-gcc"),
                        "-nostdlib", "-static", "-Wl,-Ttext=0xb0200000",
                        "-Wl,--build-id=none", str(ROOT / "a57_smpen_probe.S"),
                        "-o", str(elf)], check=True)
        subprocess.run([os.environ.get("OBJCOPY", "aarch64-linux-gnu-objcopy"),
                        "-O", "binary", str(elf), str(image)], check=True)
        args = [os.environ.get("QEMU_SYSTEM_AARCH64", "qemu-system-aarch64")]
        if os.environ.get("QEMU_DATA"):
            args += ["-L", os.environ["QEMU_DATA"]]
        args += ["-machine", "virt,secure=on,virtualization=on",
                 "-cpu", "cortex-a57", "-m", "2G", "-smp", "1",
                 "-accel", "tcg", "-nodefaults", "-nic", "none",
                 "-display", "none", "-serial", "none", "-monitor", "none",
                 "-S", "-qmp", f"unix:{tmp}/qmp,server=on,wait=off",
                 "-device", f"loader,file={image},addr={BASE:#x},force-raw=on,cpu-num=0"]
        proc = subprocess.Popen(args)
        try:
            with socket.socket(socket.AF_UNIX) as sock:
                sock.settimeout(8)
                for _ in range(80):
                    if proc.poll() is not None:
                        raise RuntimeError("QEMU exited during setup")
                    try:
                        sock.connect(str(tmp / "qmp"))
                        break
                    except OSError:
                        time.sleep(.1)
                else:
                    raise RuntimeError("QMP unavailable")
                with sock.makefile("rwb") as stream:
                    if "QMP" not in json.loads(stream.readline()):
                        raise RuntimeError("Invalid QMP greeting")
                    qmp(stream, "qmp_capabilities")
                    qmp(stream, "cont")
                    deadline = time.monotonic() + 10
                    while True:
                        time.sleep(.2)
                        qmp(stream, "pmemsave", {"val": BASE + 0x1000,
                            "size": 548, "filename": str(tmp / "mailbox")})
                        raw = (tmp / "mailbox").read_bytes()
                        if struct.unpack_from("<I", raw, 544)[0] == STOP:
                            break
                        if time.monotonic() >= deadline:
                            raise RuntimeError("Probe did not publish STOP")
                    qmp(stream, "stop")
                el, midr, mmfr0, before, requested, after, restored = struct.unpack_from("<7Q", raw)
                if el != 12 or midr & 0xff00fff0 != 0x4100d070:
                    raise RuntimeError("Wrong exception level or CPU")
                if requested != before | 0x40 or restored != before:
                    raise RuntimeError("Unexpected register lifecycle")
                print(json.dumps(dict(current_el=el, midr=hex(midr),
                    mmfr0=hex(mmfr0), cpuectlr_before=hex(before),
                    cpuectlr_requested=hex(requested),
                    cpuectlr_after=hex(after), cpuectlr_restored=hex(restored),
                    smpen_supported=bool(after & 0x40),
                    hardware_qualified=False), sort_keys=True))
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


if __name__ == "__main__":
    main()
