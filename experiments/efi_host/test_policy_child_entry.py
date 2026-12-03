"""Connect the single-threaded lab admission test to the fixed signed EFI runner."""
from pathlib import Path
import secrets
import subprocess
import sys
import time
from unittest.mock import patch

from test_policy_admission import (
    Ed25519PrivateKey, FORMAT, Gate, TAG, digest, main, reject, sealed_file,
)


def start_image(gate, handle, runner):
    # consume checks the current policy and returns the bytes owned by this handle.
    image = gate.consume(handle)
    with sealed_file("admitted-child", image) as child, sealed_file("pe-anchor", gate.pe_cert) as cert:
        fds = cert.fileno(), child.fileno()
        return subprocess.run([runner, f"/proc/self/fd/{fds[0]}", "40", f"/proc/self/fd/{fds[1]}"],
                              pass_fds=fds, timeout=15, capture_output=True, text=True, check=True)


def exercise_child(image, foreign_image, certificate):
    runner = Path(__file__).resolve().parents[2] / "build/efi-host-signed"
    signer = Ed25519PrivateKey.generate()
    vm = secrets.token_bytes(32)
    gate = Gate(vm, signer.public_key(), certificate)

    def install(generation):
        record = FORMAT.pack(TAG, vm, generation, int(time.time()) + 120, digest(image))
        gate.install(record, signer.sign(record), generation)

    def no_entry(handle):
        # Observe actual process creation at the host boundary.
        with patch.object(subprocess, "Popen", wraps=subprocess.Popen) as launches:
            reject("unknown handle", start_image, gate, handle, runner)
            launches.assert_not_called()

    install(1)
    caller_buffer = bytearray(image)
    handle = gate.authorize(caller_buffer)
    caller_buffer[:] = foreign_image
    result = start_image(gate, handle, runner)
    marker = "EFI return 0x0, AllocatePages=1 FreePages=1 GetMemoryMap=3 key=3"
    if result.stdout.splitlines().count(marker) != 1:
        raise AssertionError(result)
    print("Authorized child:", marker)
    no_entry(handle)
    no_entry(secrets.token_bytes(32))
    old = gate.authorize(image)
    install(2)
    no_entry(old)
    revoked = gate.authorize(image)
    gate.revoke(digest(certificate))
    no_entry(revoked)
    reject("revoked", gate.authorize, image)
    print("Replay, unknown, superseded and revoked handles: zero runner launches")


if __name__ == "__main__":
    main(Path(sys.argv[1]), exercise_child)
