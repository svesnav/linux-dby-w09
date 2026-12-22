#!/usr/bin/env python3
"""Package one or more DTBOs into an Android DT table, without flashing it."""
import argparse
import struct
from pathlib import Path

MAGIC = 0xD7B7AB1E
HEADER_SIZE = 32
ENTRY_SIZE = 32


def collect_overlays(paths: list[Path]) -> list[Path]:
    """Expand .dtbo file or directory arguments into a sorted list of overlays."""
    overlays: list[Path] = []
    for path in paths:
        if path.is_dir():
            overlays.extend(sorted(path.glob("*.dtbo")))
        else:
            overlays.append(path)
    if not overlays:
        raise SystemExit("No .dtbo overlays found")
    return overlays


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("overlays", nargs="+", type=Path,
                        help="One or more .dtbo files or directories")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    overlays = collect_overlays(args.overlays)
    blobs: list[bytes] = []
    for path in overlays:
        blob = path.read_bytes()
        if len(blob) < 40 or blob[:4] != b"\xd0\x0d\xfe\xed":
            raise SystemExit(f"Input is not a flattened device tree: {path}")
        blobs.append(blob)

    data_offset = HEADER_SIZE + len(blobs) * ENTRY_SIZE
    entries = bytearray()
    offset = data_offset
    for blob in blobs:
        entries += struct.pack(">8I", len(blob), offset, 0, 0, 0, 0, 0, 0)
        offset += len(blob)

    header = struct.pack(">8I", MAGIC, offset, HEADER_SIZE, ENTRY_SIZE,
                         len(blobs), HEADER_SIZE, 4096, 0)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(header + entries + b"".join(blobs))
    print(f"Packed {args.output}: {len(blobs)} overlay(s), {offset} bytes total")


if __name__ == "__main__":
    main()
