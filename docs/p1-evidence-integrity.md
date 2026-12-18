# P1 evidence integrity gate

Verify the complete contents of a sealed evidence directory at an immutable
Git revision, independently of the mutable checkout:

```sh
python3 tools/verify_p1_evidence.py docs/evidence/p1-network-cpu-20261218 --revision 8e9c9272926af6508b7a3186bd6b25ec0151c13c
python3 -m unittest discover -s tests/evidence
```

The checker accepts the lowercase SHA-256, two-space, canonical ASCII relative
path, LF-terminated manifest format used by this packet. It rejects unlisted or
missing Git blobs, duplicates, traversal components, symlinks/submodules and
mismatched hashes. The manifest itself is excluded from its coverage set; the
pinned Git commit identifies it. No evidence is executed, and a pass does not
establish execution or physical acceptance. For rollback, revert the checker,
tests and this note; the existing sealed packet is unchanged.
