#!/usr/bin/env python3
# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0
"""Write a GPT into an existing image file (sgdisk/sfdisk hang on files under WSL).

usage: write_gpt.py <image> <name>:<start_lba>:<sectors>[:<type guid>] ...
"""
import struct
import sys
import uuid
import zlib

SECTOR = 512
ENTRIES = 128
ENTRY_SIZE = 128
BASIC_DATA = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"


def header(lba, alt, last_usable, disk_guid, table_lba, table_crc):
    fields = [b"EFI PART", 0x00010000, 92, 0, 0, lba, alt, 34, last_usable,
              disk_guid, table_lba, ENTRIES, ENTRY_SIZE, table_crc]
    fmt = "<8sIIIIQQQQ16sQIII"
    crc = zlib.crc32(struct.pack(fmt, *fields))
    fields[3] = crc
    return struct.pack(fmt, *fields).ljust(SECTOR, b"\0")


def main(argv):
    path, parts = argv[1], argv[2:]
    with open(path, "r+b") as f:
        f.seek(0, 2)
        total = f.tell() // SECTOR
        table = b""
        for p in parts:
            name, start, size, *typ = p.split(":")
            start, size = int(start), int(size)
            assert start >= 34 and start + size <= total - 34, p
            table += struct.pack("<16s16sQQQ72s",
                                 uuid.UUID(typ[0] if typ else BASIC_DATA).bytes_le,
                                 uuid.uuid4().bytes_le, start, start + size - 1, 0,
                                 name.encode("utf-16-le"))
        table = table.ljust(ENTRIES * ENTRY_SIZE, b"\0")
        tcrc = zlib.crc32(table)
        disk = uuid.uuid4().bytes_le
        last = total - 34
        # protective MBR
        mbr = bytearray(SECTOR)
        mbr[446:462] = struct.pack("<BBBBBBBBII", 0, 0, 2, 0, 0xEE, 0xFF, 0xFF, 0xFF,
                                   1, min(total - 1, 0xFFFFFFFF))
        mbr[510:512] = b"\x55\xaa"
        f.seek(0)
        f.write(bytes(mbr))
        f.write(header(1, total - 1, last, disk, 2, tcrc))
        f.write(table)
        f.seek((total - 33) * SECTOR)
        f.write(table)
        f.write(header(total - 1, 1, last, disk, total - 33, tcrc))
        # self-check: header CRC as a reader computes it
        f.seek(SECTOR)
        h = bytearray(f.read(92))
        crc = struct.unpack_from("<I", h, 16)[0]
        h[16:20] = b"\0\0\0\0"
        assert zlib.crc32(h) == crc, "GPT header CRC mismatch"
    for p in parts:
        print("  " + p)


if __name__ == "__main__":
    main(sys.argv)
