"""Single-threaded Linux host experiment. Run with the exported EFI page probe."""
import hashlib
import secrets
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

from debian_grub_preflight import sealed_file


def digest(data):
    return hashlib.sha256(data).digest()


# Context tag, VM nonce, policy generation, expiration (Unix seconds), PE digest.
FORMAT = struct.Struct(">16s32sQQ32s")
TAG = b"SKR-LAB-ADMIT-v1"
PROBE_SHA = "39bd4640941faedd326f8d0327c87051bb325faa2a6c932b04d77979037fae64"


class Denied(ValueError):
    pass


class Gate:
    """One VM per instance. Controller installs policy and independently pins keys."""
    def __init__(self, vm, policy_key, pe_cert, clock=time.time):
        self.vm = vm
        self.policy_key = policy_key
        self.pe_cert = bytes(pe_cert)
        self.clock = clock
        self.generation = 0
        self.active = None
        self.pending = {}
        self.revoked = set()

    def revoke(self, identity):
        self.revoked.add(identity)
        self.pending.clear()

    def check(self, snapshot, signature, generation):
        try:
            self.policy_key.verify(signature, snapshot)
        except InvalidSignature as error:
            raise Denied("policy signature") from error
        if len(snapshot) != FORMAT.size:
            raise Denied("policy format")
        tag, vm, number, expiry, image_hash = FORMAT.unpack(snapshot)
        if tag != TAG or vm != self.vm or number != generation:
            raise Denied("policy identity")
        if expiry <= self.clock():
            raise Denied("expired")
        if self.revoked.intersection((digest(self.policy_key.public_bytes_raw()), digest(self.pe_cert))):
            raise Denied("revoked")
        return image_hash

    def install(self, snapshot, signature, generation):
        snapshot, signature = bytes(snapshot), bytes(signature)
        if generation <= self.generation:
            raise Denied("generation rollback")
        self.check(snapshot, signature, generation)
        self.active = (snapshot, signature)
        self.generation = generation
        self.pending.clear()

    def authorize(self, image):
        if self.active is None:
            raise Denied("missing policy")
        image = bytes(image)
        expected = self.check(*self.active, self.generation)
        if not image or digest(image) != expected:
            raise Denied("PE digest")
        with sealed_file("child", image) as pe, sealed_file("anchor", self.pe_cert) as cert:
            fds = (cert.fileno(), pe.fileno())
            result = subprocess.run(["sbverify", "--cert", f"/proc/self/fd/{fds[0]}",
                                     f"/proc/self/fd/{fds[1]}"], pass_fds=fds, timeout=10)
            if result.returncode:
                raise Denied("PE signature")
        token = secrets.token_bytes(32)
        self.pending[token] = (self.active, image)
        return token

    def consume(self, token):
        record = self.pending.pop(token, None)
        if record is None:
            raise Denied("unknown handle")
        policy, image = record
        if policy != self.active or self.check(*policy, self.generation) != digest(image):
            raise Denied("stale handle")
        return image


def reject(reason, function, *args):
    try:
        function(*args)
    except Denied as error:
        if str(error) != reason:
            raise
        print("PASS denial:", reason)
        return
    raise AssertionError("unexpected admission: " + reason)


def exercise(image, foreign_image, cert):
    signer = Ed25519PrivateKey.generate()
    other = Ed25519PrivateKey.generate()
    vm = secrets.token_bytes(32)
    now = [int(time.time())]
    gate = Gate(vm, signer.public_key(), cert, lambda: now[0])
    def policy(number=1, machine=vm, expiry=None, pe=image):
        return FORMAT.pack(TAG, machine, number, now[0]+60 if expiry is None else expiry, digest(pe))
    current = policy()
    sig = signer.sign(current)
    reject("missing policy", gate.authorize, image)
    reject("policy format", gate.install, b"", signer.sign(b""), 1)
    reject("policy signature", gate.install, current, other.sign(current), 1)
    reject("policy signature", gate.install, current[:-1], sig, 1)
    for snapshot, reason in [(policy(2), "policy identity"), (policy(machine=bytes(32)), "policy identity"),
                             (policy(expiry=now[0]), "expired")]:
        reject(reason, gate.install, snapshot, signer.sign(snapshot), 1)
    gate.install(current, sig, 1)
    reject("PE digest", gate.authorize, image[:-1])
    mutable = bytearray(image)
    handle = gate.authorize(mutable)
    mutable[-1] ^= 1
    separate = Gate(secrets.token_bytes(32), signer.public_key(), cert)
    reject("unknown handle", separate.consume, handle)
    if gate.consume(handle) != image:
        raise AssertionError("released different PE bytes")
    print("PASS verified immutable PE, one authorized consumption")
    reject("unknown handle", gate.consume, handle)
    handle = gate.authorize(image)
    now[0] += 60
    reject("expired", gate.consume, handle)
    next_policy = policy(2)
    gate.install(next_policy, signer.sign(next_policy), 2)
    handle = gate.authorize(image)
    foreign = policy(3, pe=foreign_image)
    gate.install(foreign, signer.sign(foreign), 3)
    reject("unknown handle", gate.consume, handle)
    reject("generation rollback", gate.install, next_policy, signer.sign(next_policy), 2)
    reject("PE signature", gate.authorize, foreign_image)
    for identity in (digest(cert), digest(signer.public_key().public_bytes_raw())):
        isolated = Gate(vm, signer.public_key(), cert, lambda: now[0])
        isolated.install(next_policy, signer.sign(next_policy), 2)
        handle = isolated.authorize(image)
        isolated.revoke(identity)
        reject("unknown handle", isolated.consume, handle)
        reject("revoked", isolated.authorize, image)


def main(probe, scenario=exercise):
    fixture = probe.read_bytes()
    if digest(fixture).hex() != PROBE_SHA:
        raise ValueError("expected exported synthetic EFI page probe")
    with tempfile.TemporaryDirectory(dir="/dev/shm") as directory:
        root = Path(directory)
        probe = root / "fixture.efi"
        probe.write_bytes(fixture)
        for name in ("trusted", "foreign"):
            key, cert, signed = (root / (name + ext) for ext in (".key", ".pem", ".efi"))
            subprocess.run(["openssl", "req", "-new", "-x509", "-nodes", "-newkey", "rsa:2048",
                            "-sha256", "-days", "1", "-subj", "/CN=lab-"+name,
                            "-keyout", key, "-out", cert], check=True, stderr=subprocess.DEVNULL)
            subprocess.run(["sbsign", "--key", key, "--cert", cert, "--output", signed, probe], check=True)
        scenario((root/"trusted.efi").read_bytes(), (root/"foreign.efi").read_bytes(),
                 (root/"trusted.pem").read_bytes())


if __name__ == "__main__":
    main(Path(sys.argv[1]))
