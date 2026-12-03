"""Run two disposable TCG guests. No KVM, host injection, disks or network."""
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import tempfile
import time

source = Path(__file__).with_name("probe.S")
signal.alarm(25)
for enabled in (True, False):
    with tempfile.TemporaryDirectory() as directory:
        obj = Path(directory) / "probe.o"
        rom = Path(directory) / "probe.bin"
        define = ["--defsym", "ENABLE_MCE=1"] if enabled else []
        subprocess.run(["as", "--64", "--defsym", "BANK_READBACK=1", *define, "-o", obj, source], check=True)
        subprocess.run(["ld", "-m", "elf_x86_64", "-Ttext=0", "--oformat=binary", "-e", "0", "-o", rom, obj], check=True)
        symbols = subprocess.check_output(["nm", obj], text=True)
        resume = 0xf0000 + int(re.search(r"^(\w+) t resume$", symbols, re.M)[1], 16)
        args = ["qemu-system-x86_64", "-machine", "pc,accel=tcg", "-cpu", "qemu64,+mce,+mca",
                "-m", "16M", "-smp", "1", "-nodefaults", "-display", "none", "-nic", "none",
                "-no-reboot", "-no-shutdown", "-bios", str(rom), "-qmp", "stdio"]
        if os.getenv("QEMU_DATA_DIR"):
            args += ["-L", os.environ["QEMU_DATA_DIR"]]
        with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as vm:
            try:
                assert "QMP" in json.loads(vm.stdout.readline())
                events = []
                def command(name, **args):
                    vm.stdin.write(json.dumps(dict(execute=name, arguments=args)) + "\n")
                    vm.stdin.flush()
                    while True:
                        response = json.loads(vm.stdout.readline())
                        if "event" in response:
                            events.append(response)
                        else:
                            return response["return"]
                def monitor(line):
                    return command("human-monitor-command", **{"command-line": line})
                command("qmp_capabilities")
                def registers():
                    return monitor("info registers")
                for _ in range(100):
                    regs = registers()
                    if "HLT=1" in regs and "CS64" in regs:
                        break
                    time.sleep(.01)
                assert f"RIP={resume:016x}" in regs, regs
                assert f"CR4={0x60 if enabled else 0x20:08x}" in regs
                flags = int(re.search(r"RFL=([0-9a-f]+)", regs)[1], 16)
                features = int(monitor("xp /1wx 0x5000").split(":")[1].strip(), 16)
                assert features & 0x4080 == 0x4080
                reply = monitor("mce 0 0 0xa000000000000001 5 0 0")
                print("enabled", enabled, "CPUID.1:EDX", hex(features), "monitor", repr(reply), flush=True)
                for _ in range(100):
                    regs = registers()
                    status = command("query-status")["status"]
                    if "RAX=000000004d434531" in regs or status == "shutdown":
                        break
                    time.sleep(.01)
                print("status", status, "marker", "RAX=000000004d434531" in regs, "events", events)
                if enabled:
                    assert "RAX=000000004d434531" in regs and "RBX=0000000000007fd8" in regs
                    frame = monitor("xp /5gx 0x7fd8")
                    words = [int(x,16) for x in re.findall(r"0x([0-9a-fA-F]+)", frame)]
                    print("frame", words)
                    assert words == [resume, 24, flags, 0x8000, 16]
                    readback = monitor("xp /2gx 0x5010")
                    values = [int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]+)", readback)]
                    assert values == [5, 0xa000000000000001], readback
                    print("guest RDMSR", readback.strip())
                    events.clear()
                    nested = monitor("mce 0 0 0xa000000000000001 5 0 0")
                    for _ in range(100):
                        if command("query-status")["status"] == "shutdown":
                            break
                        time.sleep(.01)
                    assert command("query-status")["status"] == "shutdown"
                    assert any(e.get("data", {}).get("action") == "reset" for e in events)
                    assert monitor("xp /5gx 0x7fd8") == frame
                    print("nested", repr(nested), events)
                else:
                    assert status == "shutdown" and "RAX=000000004d434531" not in regs
            finally:
                vm.kill()
