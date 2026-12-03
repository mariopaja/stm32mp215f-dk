#!/usr/bin/env python3
# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0
"""Minimal TF-A FIP packer (stand-in for fiptool, which needs OpenSSL headers).

usage: pack_fip.py <tf-a dir or uuid header dir> <out.bin> --<slot> <file> [--<slot> <file> ...]
UUIDs are read from the TF-A headers so they always match the BL2 being used.
"""
import re
import struct
import sys
from pathlib import Path

SLOTS = {
    "scp-fw": "UUID_SCP_FIRMWARE_SCP_BL2",
    "soc-fw": "UUID_EL3_RUNTIME_FIRMWARE_BL31",
    "tos-fw": "UUID_SECURE_PAYLOAD_BL32",
    "tos-fw-extra1": "UUID_SECURE_PAYLOAD_BL32_EXTRA1",
    "nt-fw": "UUID_NON_TRUSTED_FIRMWARE_BL33",
    "fw-config": "UUID_FW_CONFIG",
    "hw-config": "UUID_HW_CONFIG",
    "soc-fw-config": "UUID_SOC_FW_CONFIG",
    "ddr-fw": "UUID_DDR_FW",
}
TOC_NAME, TOC_SERIAL = 0xAA640001, 0x12345678
ALIGN = 16


def load_uuids(tfa):
    """tfa: a TF-A tree, or a directory holding just the two headers."""
    text = ""
    for rel in ("include/tools_share/firmware_image_package.h",
                "plat/st/common/include/plat_def_fip_uuid.h"):
        path = tfa / rel
        text += (path if path.exists() else tfa / path.name).read_text()
    uuids = {}
    for name, body in re.findall(r"#define\s+(UUID_\w+)\s*\\\s*\{(.*?)\}\s*\}", text, re.S):
        raw = bytes(int(b, 16) for b in re.findall(r"0x([0-9a-fA-F]{1,2})", body))
        if len(raw) == 16:
            uuids[name] = raw
    return uuids


def pack(entries):
    """entries: list of (uuid bytes, payload bytes) -> FIP image."""
    toc_size = 16 + 40 * (len(entries) + 1)
    offset = (toc_size + ALIGN - 1) // ALIGN * ALIGN
    toc = struct.pack("<IIQ", TOC_NAME, TOC_SERIAL, 0)
    body = b""
    for uuid, data in entries:
        toc += uuid + struct.pack("<QQQ", offset + len(body), len(data), 0)
        body += data + b"\0" * (-len(data) % ALIGN)
    toc += b"\0" * 16 + struct.pack("<QQQ", offset + len(body), 0, 0)
    return toc + b"\0" * (offset - len(toc)) + body


def unpack(fip):
    name, serial, _ = struct.unpack_from("<IIQ", fip)
    assert (name, serial) == (TOC_NAME, TOC_SERIAL)
    out, pos = [], 16
    while fip[pos:pos + 16] != b"\0" * 16:
        off, size, _ = struct.unpack_from("<QQQ", fip, pos + 16)
        out.append((fip[pos:pos + 16], fip[off:off + size]))
        pos += 40
    return out


def main(argv):
    tfa, out, args = Path(argv[1]), Path(argv[2]), argv[3:]
    uuids = load_uuids(tfa)
    entries = []
    for slot, path in zip(args[::2], args[1::2]):
        entries.append((uuids[SLOTS[slot.lstrip("-")]], Path(path).read_bytes()))
    fip = pack(entries)
    assert unpack(fip) == entries, "FIP round-trip mismatch"
    out.write_bytes(fip)
    for (slot, path), (_, data) in zip(zip(args[::2], args[1::2]), entries):
        print(f"  {slot:16} {len(data):8} B  {path}")
    print(f"wrote {out} ({len(fip)} B)")


if __name__ == "__main__":
    main(sys.argv)
