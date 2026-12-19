"""Read historical source bytes against their original seals; never extract them."""
from __future__ import annotations

import hashlib
from pathlib import Path, PurePosixPath
import tarfile


def load_source_snapshot(archive: Path, hashes: dict[str, str],
                         sizes: dict[str, int] | None = None) -> dict[str, bytes]:
    def require(condition: bool, detail: object) -> None:
        if not condition:
            raise ValueError(f"historical source snapshot: {detail}")

    def safe_name(name: str) -> None:
        relative = PurePosixPath(name)
        require(name and relative.parts and not relative.is_absolute() and ".." not in relative.parts
                and str(relative) == name and "\\" not in name, f"unsafe path {name}")

    require(hashes, "empty source inventory")
    for name in hashes:
        safe_name(name)
    require(sizes is None or set(sizes) == set(hashes), "size inventory")
    require(archive.is_file() and not archive.is_symlink(), archive)
    sources: dict[str, bytes] = {}
    total = 0
    with tarfile.open(archive, "r:gz") as packed:
        for member in packed:
            name = member.name
            safe_name(name)
            require(name not in sources, f"duplicate {name}")
            require(name in hashes, f"unexpected {name}")
            require(member.isfile() and not member.issparse(), f"non-regular source {name}")
            require(0 <= member.size <= 4 * 1024 * 1024, f"source size {name}")
            total += member.size
            require(total <= 32 * 1024 * 1024, "snapshot size")
            if sizes is not None:
                require(member.size == sizes[name], f"recorded size {name}")
            stream = packed.extractfile(member)
            require(stream is not None, f"source content {name}")
            with stream:
                content = stream.read(member.size + 1)
            require(len(content) == member.size, f"truncated source {name}")
            require(hashlib.sha256(content).hexdigest() == hashes[name], f"source digest {name}")
            sources[name] = content
    require(set(sources) == set(hashes), "complete source inventory")
    return sources
