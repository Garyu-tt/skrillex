# Independent initramfs preparation review

Result: PASS after the FIFO refusal fix.

Reviewed original tool SHA ff634f7b19c44f64fc7d09f0a2f40aaf3ebef91fd42db0a8658fc4438bf2d773 and corrected SHA cc83f60162d97ff0361facc62ea48931fca0c09ef95a7d8030b18a909a37eba5. The production difference is the O_NONBLOCK initial-open flag and its comment; the new author FIFO subprocess control was inspected.

CPIO four-byte positioning, bounded header/name/data extents, newc checksum rules and crc-format byte sums are checked. Every archive span, metadata byte, hardlink identity/order and TRAILER record is copied unchanged. A final parse verifies the exact archive sequence and boundaries. This matters because the Linux initramfs format resets hardlink tuples at TRAILER records; arbitrary inter-member zero padding is valid. Primary format reference: https://www.kernel.org/doc/html/latest/driver-api/early-userspace/buffer-format.html .

Gzip is decoded with the gzip wrapper, validating header/trailer CRC and ISIZE. The one-byte over-cap sentinel rejects oversized output; incomplete or ambiguous trailing data is refused. The accepted format is intentionally narrower than every Linux-supported initramfs format. Input is pinned by expected SHA plus before/after fd identity/content checks. A newly created directory and exclusive file creation preserve old results. The saved output is hashed before a completion manifest is written.

Concrete independent before/after execution: a FIFO with no writer caused the original CLI to wait until the 1-second control timeout, because its regular-file check followed a blocking open. After the O_NONBLOCK change, the same control returns exit2 with the regular-file refusal in 0.048s and creates no output. Exact receipts are fifo-negative.json and fifo-corrected.json. The existing author suite was not redundantly rerun. No guest or physical hardware was executed by this review.

The byte caps are input/output bounds, not a guarantee of total process RSS. Physical memory admission remains separate. No blocking finding remains for the owned regular stock artifact.
