"""Run with the same two package files as debian_grub_preflight.py."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from itertools import combinations
import os
import io
import builtins
from contextlib import contextmanager, ExitStack
from unittest.mock import patch

from debian_grub_preflight import SECTIONS, check_layout, preflight


@contextmanager
def guard_image_access(image):
    """Record image probes and forbid child launches during CA rejection."""
    target = os.path.abspath(image)
    attempts = []
    launches = []

    def wrap(original):
        def guarded(*args, **kwargs):
            path = args[0] if args else kwargs.get("path", kwargs.get("file"))
            if isinstance(path, (str, bytes, os.PathLike)) and os.path.abspath(os.fsdecode(path)) == target:
                attempts.append(original.__name__)
            return original(*args, **kwargs)
        return guarded

    def forbid_launch(name):
        def blocked(*args, **kwargs):
            launches.append(name)
            raise OSError("child launch forbidden before CA rejection")
        return blocked

    with ExitStack() as stack:
        for module, names in (
            (os, ("stat", "lstat", "open", "access", "readlink", "listdir", "scandir")),
            (builtins, ("open",)), (io, ("open",)),
        ):
            for name in names:
                stack.enter_context(patch.object(module, name, wrap(getattr(module, name))))
        stack.enter_context(patch.object(subprocess, "Popen", forbid_launch("subprocess.Popen")))
        for name in ("system", "posix_spawn", "posix_spawnp", "fork", "forkpty"):
            if hasattr(os, name):
                stack.enter_context(patch.object(os, name, forbid_launch("os." + name)))
        try:
            yield
        finally:
            assert not launches, f"child process attempted before CA rejection: {launches}"
            assert not attempts, f"image path accessed before CA rejection: {attempts}"


def verify_image_guard(image):
    """Exercise each image probe hook without touching the guarded path."""
    targets = [(os, name, "path") for name in
               ("stat", "lstat", "open", "access", "readlink", "listdir", "scandir")]
    targets.extend((module, "open", "file") for module in (builtins, io))
    for module, name, keyword in targets:
        original = getattr(module, name)
        calls = []

        def sentinel(*args, **kwargs):
            calls.append((args, kwargs))
            raise OSError("synthetic image probe")

        sentinel.__name__ = name
        with patch.object(module, name, sentinel):
            for args, kwargs, forbidden in (
                ((image,), {}, True),
                ((os.fsencode(image),), {}, True),
                ((), {keyword: str(image)}, True),
                ((image.with_name("unrelated.efi"),), {}, False),
            ):
                calls.clear()
                try:
                    with guard_image_access(image):
                        try:
                            getattr(module, name)(*args, **kwargs)
                        except OSError as error:
                            assert str(error) == "synthetic image probe"
                except AssertionError as error:
                    assert forbidden and str(error) == f"image path accessed before CA rejection: {[name]}", (module, name, error)
                else:
                    assert not forbidden, (module, name, args, kwargs)
                assert calls == [(args, kwargs)]
                assert getattr(module, name) is sentinel
        assert getattr(module, name) is original


def verify_child_guard(image):
    """Check each supported launch hook without ever launching a process."""
    with guard_image_access(image):
        pass
    targets = [(subprocess, "Popen", "subprocess.Popen",
                lambda: subprocess.run([sys.executable, "-c", "pass"], check=True))]
    targets.extend((os, name, "os." + name, lambda name=name: getattr(os, name)())
                   for name in ("system", "posix_spawn", "posix_spawnp", "fork", "forkpty")
                   if hasattr(os, name))

    def unexpected_launch(*args, **kwargs):
        raise AssertionError("unblocked launch reached sentinel")

    for module, name, label, invoke in targets:
        original = getattr(module, name)
        # If a hook is missing, the sentinel fails safely instead of executing it.
        with patch.object(module, name, unexpected_launch):
            try:
                with guard_image_access(image):
                    try:
                        invoke()
                    except OSError as error:
                        assert str(error) == "child launch forbidden before CA rejection"
            except AssertionError as error:
                assert str(error) == f"child process attempted before CA rejection: {[label]}", (label, error)
            else:
                raise AssertionError(f"swallowed child launch was not detected: {label}")
            assert getattr(module, name) is unexpected_launch
        assert getattr(module, name) is original


def main(image, ca, map_only=False, large_arena=False, first_entry=False, extended_entry=False, next_service=False):
    with tempfile.TemporaryDirectory() as empty:
        missing = Path(empty) / "must-not-be-read"
        execution_modes = ("first_entry", "extended_entry", "next_service")
        pairs = [*combinations(execution_modes, 2),
                 *((mode, inspection) for mode in execution_modes
                   for inspection in ("map_only", "large_arena"))]
        for left, right in pairs:
            try:
                preflight(missing, missing, **{left: True, right: True})
            except ValueError as error:
                assert str(error) == "select one execution or inspection profile"
            else:
                raise AssertionError(f"conflicting profiles accepted: {left}, {right}")
    data = bytearray(image.read_bytes())
    check_layout(data)
    table = 128 + 24 + 240
    for index, (name, start, _) in enumerate(SECTIONS):
        overlap = data.copy()
        struct.pack_into("<I", overlap, table+40*index+20, start-8)
        try:
            check_layout(overlap)
        except ValueError as error:
            assert name.decode() in str(error)
        else:
            raise AssertionError("overlapping file range accepted")
    trailer = data.copy()
    struct.pack_into("<I", trailer, 128+24+144, 0x28eff8)
    try:
        check_layout(trailer)
    except ValueError as error:
        assert "certificate table" in str(error)
    else:
        raise AssertionError("certificate overlap accepted")
    tool = Path(__file__).with_name("debian_grub_preflight.py")
    command = [sys.executable, tool]
    if next_service:
        command.append("--next-service")
    elif extended_entry:
        command.append("--extended-entry")
    elif first_entry:
        command.append("--first-entry")
    elif map_only or large_arena:
        command.append("--large-arena" if large_arena else "--map-only")
    valid = subprocess.run([*command, image, ca], check=True, timeout=20,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(valid.stdout, end="")
    if not next_service:
        assert "Entry indirect call:" not in valid.stdout
    if map_only or large_arena:
        assert "6 regions, 2682880/2682880 bytes, entry 0x11000 RX" in valid.stdout
    if first_entry and not extended_entry:
        assert "OpenProtocol dispatched: LoadedImage, resume RIP=0x14dde" in valid.stdout
        assert "Entry stop: retired=128 RIP=0x18f6f step budget exhausted" in valid.stdout
        assert "OpenProtocol stopped" not in valid.stdout
        assert "no ConsoleIn" not in valid.stdout
        assert "Exact arena ownership verified:" not in valid.stdout
        assert "AllocatePages returned:" not in valid.stdout
        assert "AllocatePool returned:" not in valid.stdout
        assert "GetMemoryMap returned:" not in valid.stdout
    if extended_entry or next_service:
        dispatch = "OpenProtocol dispatched: LoadedImage, resume RIP=0x14dde"
        refused = "OpenProtocol returned EFI_INVALID_PARAMETER: no ConsoleIn, resume RIP=0x14dde"
        allocated = "AllocatePages returned: status=0x0 pages=6 address=0x400000 resume RIP=0x1662b"
        pooled = "AllocatePool returned: status=0x0 size=24 address=0x406000 resume RIP=0x166b6"
        memory_map = "GetMemoryMap returned: status=0x0 bytes=120 resume RIP=0x16831"
        ownership = "Exact arena ownership verified: 8192 pages"
        exact = "AllocatePages returned: status=0x0 pages=8192 address=0x410000 resume RIP=0x1662b"
        second_pool = "Second AllocatePool returned: status=0x0 size=24 address=0x407000 resume RIP=0x166b6"
        stop = ("Entry stop: retired=1962 RIP=0x150fb status=guest interrupt or segment fault opcode=0x41" if next_service else
                "Entry stop: retired=1024 RIP=0x17267 step budget exhausted")
        assert valid.stdout.count(dispatch) == 1
        assert valid.stdout.count(refused) == 1
        assert valid.stdout.index(dispatch) < valid.stdout.index(refused)
        assert valid.stdout.count(allocated) == 1
        assert valid.stdout.index(refused) < valid.stdout.index(allocated)
        assert valid.stdout.count(pooled) == 1
        assert valid.stdout.index(allocated) < valid.stdout.index(pooled)
        assert valid.stdout.count(memory_map) == 1
        assert valid.stdout.index(pooled) < valid.stdout.index(memory_map)
        assert valid.stdout.count(exact) == 1
        assert valid.stdout.count(ownership) == 1
        assert valid.stdout.count(second_pool) == 1
        assert valid.stdout.index(memory_map) < valid.stdout.index(ownership) < valid.stdout.index(exact)
        assert valid.stdout.index(exact) < valid.stdout.index(second_pool) < valid.stdout.index(stop)
        returned = "FreePages returned: address=0x400000 pages=6 resume RIP=0x16519"
        pool_freed = "FreePool returned: address=0x406000 resume RIP=0x16565"
        if next_service:
            assert valid.stdout.count("Entry indirect call:") == 1
            assert valid.stdout.count("Entry indirect call: R15=0x0 offset=0x48 target unavailable") == 1
            assert valid.stdout.index(stop) < valid.stdout.index("Entry indirect call:")
            assert valid.stdout.count(returned) == 1
            assert valid.stdout.count(pool_freed) == 1
            assert valid.stdout.index(second_pool) < valid.stdout.index(returned)
            assert valid.stdout.index(returned) < valid.stdout.index(pool_freed) < valid.stdout.index(stop)
        else:
            assert returned not in valid.stdout and pool_freed not in valid.stdout
        assert "Entry firmware return stopped:" not in valid.stdout
    if large_arena:
        assert "8192 pages allocated, 16 more allocated" in valid.stdout
    with tempfile.TemporaryDirectory() as temp:
        damaged = Path(temp) / "changed.efi"
        data[0x1000] ^= 1
        damaged.write_bytes(data)
        other_ca = Path(temp) / "changed-ca.der"
        ca_bytes = bytearray(ca.read_bytes())
        ca_bytes[-1] ^= 1
        other_ca.write_bytes(ca_bytes)
        missing_image = Path(temp) / "must-not-open.efi"
        assert not missing_image.exists()
        verify_child_guard(missing_image)
        verify_image_guard(missing_image)
        for profile in ("", "map_only", "large_arena", "first_entry", "extended_entry", "next_service"):
            options = {profile: True} if profile else {}
            with guard_image_access(missing_image):
                try:
                    preflight(missing_image, other_ca, **options)
                except ValueError as error:
                    assert str(error) == "unexpected Debian CA"
                else:
                    raise AssertionError(f"unpinned CA accepted: {profile}")
            guarded_cli = (
                'import runpy, sys; from pathlib import Path; '
                'sys.path.insert(0, str(Path(sys.argv[1]).parent)); '
                'from test_debian_grub_preflight import guard_image_access; '
                'sys.argv = sys.argv[1:];\n'
                'with guard_image_access(Path(sys.argv[-2])): '
                'runpy.run_path(sys.argv[0], run_name="__main__")'
            )
            cli = [sys.executable, "-c", guarded_cli, tool]
            if profile:
                cli.append("--" + profile.replace("_", "-"))
            rejected = subprocess.run([*cli, missing_image, other_ca], timeout=20,
                                      capture_output=True, text=True)
            assert rejected.returncode == 1, (profile, rejected)
            assert rejected.stdout == "", (profile, rejected.stdout)
            assert rejected.stderr.strip() == "Preflight rejected: unexpected Debian CA"
        assert not missing_image.exists()
        for program, anchor, reason in (
            (damaged, ca, "Signature verification failed"),
            (image, other_ca, "Preflight rejected: unexpected Debian CA"),
        ):
            result = subprocess.run([*command, program, anchor], timeout=20,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            print(result.stdout, end="")
            assert result.returncode == 1 and reason in result.stdout
            for marker in (
                "Signature verification OK", "Entry stop:", "Entry indirect call:",
                "OpenProtocol dispatched:", "OpenProtocol stopped", "no ConsoleIn",
                "Exact arena ownership verified:", "AllocatePages returned:",
                "AllocatePool returned:", "GetMemoryMap returned:",
                "FreePages returned:", "FreePool returned:",
                "Preflight passed", "Physical image map:",
            ):
                assert marker not in result.stdout, (reason, marker)


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("ca", type=Path)
    parser.add_argument("--map-only", action="store_true")
    parser.add_argument("--large-arena", action="store_true", help="inspect with an independently backed 8208-page arena")
    parser.add_argument("--first-entry", action="store_true")
    parser.add_argument("--extended-entry", action="store_true")
    parser.add_argument("--next-service", action="store_true")
    args = parser.parse_args()
    main(args.image, args.ca, args.map_only, args.large_arena, args.first_entry, args.extended_entry, args.next_service)
