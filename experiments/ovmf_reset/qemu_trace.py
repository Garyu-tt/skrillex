"""Single-step the first reset instruction via QEMU's local stdio GDB stub."""
import hashlib
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import tempfile

code, template = map(Path, sys.argv[1:])
digest = "1a46295574430cfb7f825ee3e4dc64b052acbef08e310377ed7c64cb757a9dc1"
if hashlib.sha256(code.read_bytes()).hexdigest() != digest:
    sys.exit("unexpected OVMF CODE")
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
        for phase in ("reset", "after one step"):
            rc, regs = request("qRcmd," + b"info registers".hex())
            if rc != "OK":
                raise RuntimeError(rc)
            values = [re.search(p,regs).group(1).lower() for p in
                      (r"EIP=([0-9a-fA-F]+)",r"EAX=([0-9a-fA-F]+)",r"CR0=([0-9a-fA-F]+)",
                       r"CS =([0-9a-fA-F]+ [0-9a-fA-F]+ [0-9a-fA-F]+)")]
            print(phase, *values, flush=True)
            ip, ax, cr0 = (int(s,16) for s in values[:3])
            if (ip,ax,cr0) != ((0xfff0,0,0x60000010) if phase=="reset" else (0xfff3,0x60000010,0x60000010)):
                raise RuntimeError("unexpected reset transition")
            if tuple(int(x,16) for x in values[3].split())!=(0xf000,0xffff0000,0xffff):
                raise RuntimeError("unexpected CS cache")
            if phase=="reset" and not request("s")[0].startswith(("T05","S05")):
                raise RuntimeError("single step did not stop")
    finally:
        signal.alarm(0)
        proc.kill()
        proc.wait()
