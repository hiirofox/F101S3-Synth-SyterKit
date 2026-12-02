#!/usr/bin/env python3
"""Wrap a YuzukiNeko PSRAM ELF payload as FARD v2 and assemble the SPI NOR image."""

import argparse
from pathlib import Path
import struct

# Compact application slot from boards/yuzukineko/app_sram/flash-boot/main.c.
HEADER_OFFSET = 0x00010000
APP_SLOT_END = 0x00050000  # Exclusive end, where the UF2 system slot starts.
HEADER_SIZE = 0x1000
APP_MAX_SIZE = APP_SLOT_END - HEADER_OFFSET - HEADER_SIZE
SPL_MAX_SIZE = HEADER_OFFSET
PSRAM_BASE = 0x40000000
PSRAM_END = 0x40A00000  # flash-boot's temporary training heap starts here.


def validate_payload(elf, payload):
    if len(elf) < 52 or elf[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("payload ELF must be ELF32 little-endian")
    file_type, machine = struct.unpack_from("<HH", elf, 16)
    entry, phoff = struct.unpack_from("<II", elf, 24)
    flags, = struct.unpack_from("<I", elf, 36)
    phsize, phnum = struct.unpack_from("<HH", elf, 42)
    if (file_type, machine) != (2, 243) or flags & 0x6:
        raise ValueError("payload ELF must be an RV32 executable with the soft-float ABI")
    if entry != PSRAM_BASE or phsize != 32 or phoff + phsize * phnum > len(elf):
        raise ValueError("unexpected payload entry or ELF program header table")
    has_entry_segment = False
    used_end = 0
    for offset in range(phoff, phoff + phsize * phnum, phsize):
        typ, pos, vaddr, paddr, filesz, memsz, perms, _ = struct.unpack_from(
            "<8I", elf, offset
        )
        if typ != 1 or memsz == 0:
            continue
        if vaddr != paddr or not PSRAM_BASE <= paddr < paddr + memsz <= PSRAM_END:
            raise ValueError("payload load segment falls outside the PSRAM application region")
        end = paddr - PSRAM_BASE + filesz
        if filesz > memsz or pos + filesz > len(elf):
            raise ValueError("invalid payload ELF segment size")
        if filesz and payload[end - filesz:end] != elf[pos:pos + filesz]:
            raise ValueError("raw payload does not match the ELF load segments")
        if filesz:
            used_end = max(used_end, end)
        if paddr == entry and filesz and perms & 1:
            has_entry_segment = True
    if not has_entry_segment or used_end != len(payload):
        raise ValueError("raw payload does not begin at the ELF entry or has extra data")
    if not 0 < len(payload) <= APP_MAX_SIZE:
        raise ValueError(f"raw payload must fit the {APP_MAX_SIZE:#x}-byte compact FARD slot")
    return entry


def package(args):
    spl = args.spl.read_bytes()
    if not 20 <= len(spl) <= SPL_MAX_SIZE or spl[4:12] != b"eGON.BT0":
        raise ValueError("SPL must be an eGON.BT0 flash-boot image of at most 64 KiB")
    if struct.unpack_from("<I", spl, 16)[0] != len(spl):
        raise ValueError("SPL header size does not match its file size")
    if len(spl) % 4:
        raise ValueError("SPL image is not word aligned")
    checksum, = struct.unpack_from("<I", spl, 12)
    words = struct.iter_unpack("<I", spl)
    # mksunxi computes the checksum with this seed in the checksum field.
    if (sum(word for (word,) in words) - checksum + 0x5F0A6C39) & 0xFFFFFFFF != checksum:
        raise ValueError("invalid eGON SPL checksum")
    payload = args.payload.read_bytes()
    entry = validate_payload(args.elf.read_bytes(), payload)
    header = struct.pack("<4s7I", b"FARD", 2, entry, len(payload), 0, 0, 0, 0)
    fard = header.ljust(HEADER_SIZE, b"\xff") + payload
    args.fard.write_bytes(fard)
    args.flash.write_bytes(spl.ljust(HEADER_OFFSET, b"\xff") + fard)
    print(f"FARD: {args.fard} ({len(fard)} bytes, PSRAM entry {entry:#010x})")
    print(f"SPI NOR image: {args.flash} ({HEADER_OFFSET + len(fard)} bytes, flash offset 0x0)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("spl", "elf", "payload", "fard", "flash"):
        parser.add_argument(f"--{name}", type=Path, required=True)
    options = parser.parse_args()
    try:
        package(options)
    except (OSError, ValueError) as error:
        parser.exit(1, f"error: {error}\n")
