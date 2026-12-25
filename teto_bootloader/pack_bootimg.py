#!/usr/bin/env python3
"""Minimal Android boot.img v0 packer matching mkbootimg --header_version 0 --pagesize 4096."""

from __future__ import annotations

import argparse
import hashlib
import struct
from pathlib import Path


def pad(data: bytes, page: int) -> bytes:
    rem = len(data) % page
    return data if rem == 0 else data + b"\x00" * (page - rem)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--base", type=lambda x: int(x, 0), default=0xA0000000)
    ap.add_argument("--kernel_offset", type=lambda x: int(x, 0), default=0x00080000)
    ap.add_argument("--ramdisk_offset", type=lambda x: int(x, 0), default=0x01000000)
    ap.add_argument("--second_offset", type=lambda x: int(x, 0), default=0x00F00000)
    ap.add_argument("--tags_offset", type=lambda x: int(x, 0), default=0x00000100)
    ap.add_argument("--header_version", type=int, default=0)
    ap.add_argument("--pagesize", type=int, default=4096)
    ap.add_argument("--cmdline", default="")
    ap.add_argument("-o", "--output", required=True)
    args = ap.parse_args()

    kernel = Path(args.kernel).read_bytes()
    h = hashlib.sha1()
    h.update(kernel); h.update(struct.pack("<I", len(kernel)))
    h.update(b""); h.update(struct.pack("<I", 0))
    h.update(b""); h.update(struct.pack("<I", 0))
    digest = h.digest() + b"\x00" * 12

    cmd = args.cmdline.encode("utf-8")[:512]
    cmd_main = cmd.ljust(512, b"\x00")
    cmd_extra = b"\x00" * 1024

    hdr = struct.pack(
        "<8s10I16s512s32s1024s",
        b"ANDROID!",
        len(kernel),
        args.base + args.kernel_offset,
        0,
        0,
        0,
        0,
        args.base + args.tags_offset,
        args.pagesize,
        args.header_version,
        0,
        b"\x00" * 16,
        cmd_main,
        digest,
        cmd_extra,
    )
    out = pad(hdr, args.pagesize) + pad(kernel, args.pagesize)
    Path(args.output).write_bytes(out)


if __name__ == "__main__":
    main()
