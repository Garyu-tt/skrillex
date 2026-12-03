"""Compare the reset trampoline and trace through the first LGDT boundary via QEMU's local stdio GDB stub."""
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
if len(states)!=20:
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
        for step in range(len(states)):
            rc, regs = request("qRcmd," + b"info registers".hex())
            if rc != "OK":
                raise RuntimeError(rc)
            def reg(name):
                return int(re.search(rf"\b{name}=([0-9a-fA-F]+)",regs)[1],16)
            def segment(name):
                fields=re.search(rf"\b{name} =([0-9a-fA-F]+ [0-9a-fA-F]+ [0-9a-fA-F]+)",regs)[1]
                return [int(x,16) for x in fields.split()]
            ip=reg("EIP")
            cs=segment("CS")
            def memory(addr,length):
                data,_=request(f"m{addr:x},{length:x}")
                if len(data)!=2*length:
                    raise RuntimeError(f"memory read at {addr:#x}: {data}")
                return int(data,16)
            current=[ip,reg("CR0"),*cs,reg("EFL"),*segment("DS")]
            current.extend(reg(name) for name in ("EAX","ECX","EDX","EBX","ESP","EBP","ESI","EDI"))
            gdt=re.search(r"GDT=\s*([0-9a-fA-F]+)\s+([0-9a-fA-F]+)",regs)
            current.extend(int(x,16) for x in gdt.groups())
            cs_flags=int(re.search(r"\bCS =\w+ \w+ \w+ (\w+)",regs)[1],16)
            current.append((cs_flags>>22)&1)
            current.append(memory(cs[1]+ip,3))
            expected=states[step].copy()
            if step>=2:
                current[5]&=~0x10
                expected[5]&=~0x10
            if current!=expected:
                raise RuntimeError(f"step {step}: {current} != {expected}")
            print("matched",step,*(f"{v:x}" for v in current))
            if step==14:
                addr=cs[1]+(reg("EBX")&0xffff)
                if f"operand {addr:08x} {memory(addr,6):012x}" not in local:
                    raise RuntimeError("LGDT operand mismatch")
            if step==17:
                selector=int.from_bytes(bytes.fromhex(f"{memory(cs[1]+ip+6,2):04x}"),"little")
                address=int(gdt[1],16)+(selector&0xfff8)
                print(f"descriptor {address:08x} {memory(address,8):016x}")
            if step==19:
                if reg("CR4")!=0 or memory(cs[1]+ip,3)!=0x0f22e0:
                    raise RuntimeError("unexpected CR4 boundary")
                if not request("s")[0].startswith(("T05","S05")):
                    raise RuntimeError("reference CR4 step failed")
                rc,after=request("qRcmd," + b"info registers".hex())
                if rc!="OK" or "CR4=00000640" not in after or "EIP=fffffeb7" not in after:
                    raise RuntimeError(after)
                print("QEMU only: CR4=00000640 EIP=fffffeb7")
            if step+1<len(states) and not request("s")[0].startswith(("T05","S05")):
                raise RuntimeError("single step did not stop")
    finally:
        signal.alarm(0)
        proc.kill()
        proc.wait()
