#!/usr/bin/env python3
import struct
import sys
from pathlib import Path


def create_shortcut(target: str) -> bytes:
    target = target.replace("/", "\\")
    if not target.startswith("\\") or "\\" not in target[1:]:
        raise ValueError("shortcut target must be an absolute rooted path")

    base, name = target.rsplit("\\", 1)
    if not base or not name:
        raise ValueError("shortcut target must name a file")

    base_ansi = base.encode("cp1252") + b"\0"
    name_ansi = name.encode("cp1252") + b"\0"
    base_unicode = base.encode("utf-16le") + b"\0\0"
    name_unicode = name.encode("utf-16le") + b"\0\0"
    volume_label = b"DISCOUNT\0"

    header_size = 0x24
    volume_id_offset = header_size
    volume_id = struct.pack("<4I", 16 + len(volume_label), 3, 0, 16) + volume_label
    base_ansi_offset = volume_id_offset + len(volume_id)
    name_ansi_offset = base_ansi_offset + len(base_ansi)
    base_unicode_offset = name_ansi_offset + len(name_ansi)
    name_unicode_offset = base_unicode_offset + len(base_unicode)
    link_info_size = name_unicode_offset + len(name_unicode)

    link_info = struct.pack(
        "<9I",
        link_info_size,
        header_size,
        1,
        volume_id_offset,
        base_ansi_offset,
        0,
        name_ansi_offset,
        base_unicode_offset,
        name_unicode_offset,
    )
    link_info += volume_id + base_ansi + name_ansi + base_unicode + name_unicode

    header = bytearray(0x4C)
    struct.pack_into("<I", header, 0, 0x4C)
    header[4:20] = bytes.fromhex("0114020000000000C000000000000046")
    struct.pack_into("<I", header, 20, 0x2)
    struct.pack_into("<I", header, 24, 0x80)
    struct.pack_into("<I", header, 60, 1)

    return bytes(header) + link_info + b"\0\0\0\0"


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: create_shortcut.py OUTPUT.lnk TARGET", file=sys.stderr)
        return 2
    output = Path(sys.argv[1])
    try:
        data = create_shortcut(sys.argv[2])
    except (UnicodeEncodeError, ValueError) as error:
        print(f"create_shortcut.py: {error}", file=sys.stderr)
        return 2
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
