"""Check the measured OVMF CPUID branch and first CS64 checkpoint in QEMU."""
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
rom = code.read_bytes()
if hashlib.sha256(rom).hexdigest() != digest:
    sys.exit("unexpected OVMF CODE")
base=2**32-len(rom)
with tempfile.TemporaryDirectory() as tmp:
    code = Path(tmp) / "code.fd"
    code.write_bytes(rom)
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
    signal.alarm(90)
    try:
        for ip in (0xfffffbbd,0xfffffbbf,0xfffffc24,0xfffff735,0xfffff737,0xfffff769,0xfffff76c,0xfffff773):
            address=f"{ip:x},1"
            assert request("Z1,"+address)[0]=="OK"
            assert request("c")[0].startswith(("T05","S05"))
            assert request("z1,"+address)[0]=="OK"
            rc,regs=request("qRcmd,"+b"info registers".hex())
            assert rc=="OK" and re.search(r"(?:EIP|RIP)=0*"+f"{ip:x}"+r"\b",regs)
            print(regs,flush=True)
        for addr, expected in ((0x800000,0x801023),(0x801018,0x805023),(0x805ff8,0xffe000e3)):
            val=request(f"m{addr:x},8")[0]
            print(hex(addr),val)
            assert int.from_bytes(bytes.fromhex(val),"little") == expected
        assert re.search(r"CR0=80000033 CR2=0+ CR3=0*800000 CR4=00000660",regs)
        assert re.search(r"CS =0038 0+ ffffffff 00af9b00",regs)
        assert re.search(r"GDT= +0*fffffed0 0000003f",regs)
        assert request("mfffff773,2")[0]=="85db"
        assert "CS64" in regs and "EFER=0000000000000500" in regs
        controls = re.search(r"CR0=(\w+) CR2=\w+ CR3=(\w+) CR4=(\w+)", regs)
        tables = bytearray()
        for address in range(0x800000, 0x806000, 256):
            block = bytes.fromhex(request(f"m{address:x},100")[0])
            assert len(block) == 256
            tables.extend(block)
        subprocess.run([sys.argv[3], *controls.groups()], input=tables, check=True)
        if len(sys.argv) == 5:
            # The captured register text and authenticated ROM are immutable.
            def reg(snapshot, name):
                return int(re.search(r"\b" + name + r"\s*=([0-9a-fA-F]+)", snapshot)[1], 16)
            names = "RAX RCX RDX RBX RSP RBP RSI RDI R8 R9 R10 R11 R12 R13 R14 R15".split()
            rip = reg(regs,"RIP")
            # The three validated entries above select the top 2 MiB leaf.
            leaf = int.from_bytes(tables[0x5ff8:0x6000],"little")
            assert leaf == 0xffe000e3
            physical = (leaf & 0x000fffffffe00000) | (rip & 0x1fffff)
            assert physical == rip and base <= physical < 2**32-1
            instruction = rom[physical-base:physical-base+2]
            rc, physical_dump = request("qRcmd," + f"xp /2bx 0x{physical:x}".encode().hex())
            assert rc == "OK"
            assert bytes(int(x,16) for x in re.findall(r"0x([0-9a-fA-F]{2})\b",physical_dump)) == instruction == bytes.fromhex("85db")
            def inspect(gprs, flags):
                args = [sys.argv[4], *(f"{v:x}" for v in [rip,flags,*gprs])]
                result = subprocess.check_output(args,input=instruction).split()
                return tuple(int(x,16) for x in result)
            gprs = [reg(regs,n) for n in names]
            prediction = inspect(gprs,reg(regs,"RFL"))
            assert request("s")[0].startswith(("T05","S05"))
            rc, after = request("qRcmd,"+b"info registers".hex())
            assert rc=="OK" and gprs == [reg(after,n) for n in names]
            assert prediction == (reg(after,"RIP"),reg(after,"RFL") & ~0x10)
            print(after)
            print(f"QEMU and pure IR: RIP {rip:#x} -> {prediction[0]:#x}, RFLAGS excluding AF {prediction[1]:#x}")
            # Discriminating control: the measured zero operand already had ZF/PF set.
            other = gprs.copy()
            other[3] = 0xffffffff80000001
            assert inspect(other,0x847) == (rip+2,0x82)
    finally:
        signal.alarm(0)
        proc.kill()
        proc.wait()
