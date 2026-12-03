"""Compare the reset trampoline and trace up to 16 instructions via QEMU's local stdio GDB stub."""
import hashlib
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile

code, template = map(Path, sys.argv[1:3])
digest = "1a46295574430cfb7f825ee3e4dc64b052acbef08e310377ed7c64cb757a9dc1"
if hashlib.sha256(code.read_bytes()).hexdigest() != digest:
    sys.exit("unexpected OVMF CODE")
local = subprocess.run([sys.argv[3], str(code)], capture_output=True, text=True,
                       check=True, timeout=5).stdout.splitlines()
states = [[int(x,16) for x in line.split()[2:]] for line in local if line.startswith("state ")]
if len(states)!=5:
    raise RuntimeError("missing reset interpreter states")
with tempfile.TemporaryDirectory() as tmp:
    bank = Path(tmp) / "vars.fd"
    bank.write_bytes(template.read_bytes())
    command = ["qemu-system-x86_64", "-S", "-gdb", "stdio", "-nodefaults", "-nic", "none",
               "-display", "none", "-serial", "none", "-monitor", "none", "-no-reboot",
               "-machine", "q35,smm=on,accel=tcg", "-m", "64M",
               "-global", "driver=cfi.pflash01,property=secure,value=on",
               "-drive", f"if=pflash,unit=0,format=raw,readonly=on,file={code}",
               "-drive", f"if=pflash,unit=1,format=raw,file={bank}"]
    if os.getenv("QEMU_DATA_DIR"):
        command.extend(["-L", os.environ["QEMU_DATA_DIR"]])
    proc = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    def send(data):
        proc.stdin.write(data)
        proc.stdin.flush()
    def request(cmd):
        data = cmd.encode()
        send(b"$"+data+b"#"+f"{sum(data)%256:02x}".encode())
        output = bytearray()
        while True:
            c = proc.stdout.read(1)
            if c == b"+":
                continue
            if c != b"$":
                raise RuntimeError(f"unexpected GDB prefix {c!r}")
            packet = bytearray()
            while (c := proc.stdout.read(1)) != b"#":
                if not c or len(packet)>65536:
                    raise RuntimeError("incomplete GDB response")
                packet.extend(c)
            if int(proc.stdout.read(2),16) != sum(packet)%256:
                raise RuntimeError("invalid GDB checksum")
            send(b"+")
            if packet.startswith(b"O") and packet != b"OK":
                output.extend(bytes.fromhex(packet[1:].decode()))
            else:
                return packet.decode(), output.decode()
    def timeout(*_):
        raise TimeoutError("reset trace exceeded 10 seconds")
    signal.signal(signal.SIGALRM,timeout)
    signal.alarm(10)
    try:
        for step in range(17):
            rc, regs = request("qRcmd," + b"info registers".hex())
            if rc != "OK":
                raise RuntimeError(rc)
            values = [re.search(p,regs).group(1).lower() for p in
                      (r"EIP=([0-9a-fA-F]+)",r"EAX=([0-9a-fA-F]+)",r"CR0=([0-9a-fA-F]+)",
                       r"CS =([0-9a-fA-F]+ [0-9a-fA-F]+ [0-9a-fA-F]+)")]
            flags=int(re.search(r"EFL=([0-9a-fA-F]+)",regs)[1],16)
            print(step,*values,f"{flags:08x}",flush=True)
            if step < len(states):
                current = [int(x,16) for x in " ".join(values).split()] + [flags]
                expected = states[step].copy()
                # AF is architecturally undefined after TEST. The other flags
                # remain comparable across both jumps.
                if step >= 2:
                    current[-1] &= ~0x10
                    expected[-1] &= ~0x10
                if current != expected:
                    raise RuntimeError(f"step {step}: {current} != {expected}")
                others = tuple(re.search(rf"{name}=([0-9a-fA-F]+)",regs)[1]
                               for name in ("EBX","ECX","EDX","ESI","EDI","EBP","ESP"))
                if step == 0:
                    initial = others
                elif others != initial:
                    raise RuntimeError("unexpected GPR change")
            if step<16 and not request("s")[0].startswith(("T05","S05")):
                raise RuntimeError("single step did not stop")
    finally:
        signal.alarm(0)
        proc.kill()
        proc.wait()
