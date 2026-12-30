#!/usr/bin/env python3
"""Verify every BA2LimitSF patch span against a supported Starfield PE image."""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path


SITES_116236 = (
    ("Archive2 name lookup", 0x27DF900, "48 89 5C 24 18"),
    ("Archive2 stream registration", 0x27DFA10, "48 89 5C 24 10"),
    ("Archive2 entry registration bound", 0x27DFB80, "44 89 44 24 18"),
    ("Archive2 central entry insertion", 0x27DF700, "48 89 5C 24 18"),
    ("Archive2 clear", 0x27DFEB0, "40 53 48 83 EC 20"),
    ("Archive2 non-deleting destructor", 0x27E0070, "40 53 48 83 EC 20"),
    ("Archive2 manager constructor", 0x27E0140, "48 89 4C 24 08"),
    ("Archive2 16-bit entry producer", 0x27DFC6E,
     "44 88 75 B8 48 8B 46 10"),
    ("Archive2 bulk 16-bit entry producer", 0x27E0753,
     "8B 44 24 50 88 44 24 28"),
    ("Archive2 bulk full registration index", 0x27E0A3B,
     "45 0F B6 C9"),
    ("Archive2 bulk entry insertion", 0x27E08AE, "E8 7D 53 00 00"),
    ("Archive2 ReaderStream full-index propagation", 0x27E3D5B,
     "41 0B CB 89 4A 44"),
    ("Archive2 ReaderStream clone full index", 0x27E22E9,
     "FF 23 00 00"),
    ("Archive2 async reader stream resolve", 0x27E3151,
     "48 8B 4B 20 8B 56 44 0F B6 D2 3B 91 30 1C 00 00 73 20 "
     "48 8B 94 D1 30 08 00 00"),
    ("Archive2 reader stream resolve", 0x27E3C4D,
     "48 8B 4B 20 0F B6 07 3B 81 30 1C 00 00 0F 83 81 01 00 00 "
     "33 DB 48 89 9C 24 98 00 00 00 48 8B 54 C1 30 8B F3"),
    ("Archive2 async retrieve stream resolve", 0x27E3F36,
     "48 8B 49 20 0F B6 06 3B 81 30 1C 00 00 0F 83 66 01 00 00 "
     "33 FF 48 89 7C 24 70 48 89 BC 24 80 00 00 00 "
     "48 8B 8C C1 30 08 00 00"),
    ("Archive2 replicate stream resolve", 0x27E5201,
     "0F B6 07 48 8B 4C 24 60 3B 81 30 1C 00 00 0F 83 92 00 00 00 "
     "33 DB 48 89 9C 24 A8 00 00 00 48 8B 54 C1 30"),
    ("Archive2 replicated entry full index", 0x27E43FD,
     "4C 8D 4F 10 4C 8D 45 E7 48 8D 55 D7 E8 22 18 00 00 "
     "44 0F B6 C8"),
    ("Texture ArchiveLayer constructor", 0x24909D0, "48 89 5C 24 18"),
    ("Texture ArchiveLayer destructor body", 0x2490C90, "48 89 5C 24 08"),
    ("Texture ArchiveLayer clear", 0x24914E0, "48 89 5C 24 10"),
    ("Texture archive overflow lookup", 0x2491113,
     "45 8B FD 44 39 6B 3C 0F 86 B1 01 00 00"),
    ("Texture 16-bit entry producer", 0x24911B9,
     "44 88 60 0C 48 8B 47 08"),
    ("Texture accepted entry full index", 0x24912AC,
     "84 C0 75 08 48 8B D3 E8 98 EA FF FF"),
    ("Texture full registration index", 0x24912DF, "41 0F B6 EC"),
    ("Texture archive sidecar tables", 0x249133B,
     "48 8D 45 04 48 8D 04 40 48 8D 14 86 8B 43 28 89 42 08 "
     "8B 4B 24 48 C1 E1 20 8B 43 20 48 0B C8 89 0A 48 C1 E9 20 "
     "89 4A 04 44 89 BC AE 30 0C 00 00"),
    ("Texture replacement metadata sidecar", 0x2491466,
     "44 89 BC AE 30 0C 00 00"),
    ("TextureLoad full stream index", 0x24C4A46,
     "B8 01 00 00 00 0F B6 72 0C 48 89 4C 24 20 48 89 54 24 28"),
    ("TextureLoad extended archive metadata", 0x24C4C11,
     "4C 8B 03 48 8B 43 08 0F B6 48 0C 49 8B 80 B0 00 00 00 "
     "8B 8C 88 48 10 00 00 89 4C 24 64"),
)


RVA_116244 = {
    0x27DF900: 0x27DD230,
    0x27DFA10: 0x27DD340,
    0x27DFB80: 0x27DD4B0,
    0x27DF700: 0x27DD030,
    0x27DFEB0: 0x27DD7E0,
    0x27E0070: 0x27DD9A0,
    0x27E0140: 0x27DDA70,
    0x27DFC6E: 0x27DD59E,
    0x27E0753: 0x27DE083,
    0x27E0A3B: 0x27DE36B,
    0x27E08AE: 0x27DE1DE,
    0x27E3D5B: 0x27E166B,
    0x27E22E9: 0x27DFC19,
    0x27E3151: 0x27E0A81,
    0x27E3C4D: 0x27E155D,
    0x27E3F36: 0x27E1846,
    0x27E5201: 0x27E2B11,
    0x27E43FD: 0x27E1D0D,
    0x24909D0: 0x248E750,
    0x2490C90: 0x248EA10,
    0x24914E0: 0x248F260,
    0x2491113: 0x248EE93,
    0x24911B9: 0x248EF39,
    0x24912AC: 0x248F02C,
    0x24912DF: 0x248F05F,
    0x249133B: 0x248F0BB,
    0x2491466: 0x248F1E6,
    0x24C4A46: 0x24C2816,
    0x24C4C11: 0x24C29E1,
}

EXPECTED_116244 = {
    0x27E08AE: "E8 2D 53 00 00",
    0x27E43FD:
        "4C 8D 4F 10 4C 8D 45 E7 48 8D 55 D7 E8 F2 17 00 00 "
        "44 0F B6 C8",
}

SITES_116244 = tuple(
    (name, RVA_116244[rva], EXPECTED_116244.get(rva, expected))
    for name, rva, expected in SITES_116236
)

MANIFESTS = {
    "1.16.236.0": SITES_116236,
    "1.16.244.0": SITES_116244,
}


def sections(image: bytes) -> list[tuple[int, int, int]]:
    pe = struct.unpack_from("<I", image, 0x3C)[0]
    if image[pe : pe + 4] != b"PE\0\0":
        raise ValueError("not a PE image")
    count = struct.unpack_from("<H", image, pe + 6)[0]
    optional_size = struct.unpack_from("<H", image, pe + 20)[0]
    table = pe + 24 + optional_size
    result = []
    for index in range(count):
        offset = table + index * 40
        virtual_size, rva, raw_size, raw_offset = struct.unpack_from(
            "<IIII", image, offset + 8
        )
        result.append((rva, max(virtual_size, raw_size), raw_offset))
    return result


def rva_bytes(image: bytes, pe_sections: list[tuple[int, int, int]],
              rva: int, size: int) -> bytes:
    for start, span, raw_offset in pe_sections:
        if start <= rva and rva + size <= start + span:
            file_offset = raw_offset + rva - start
            return image[file_offset : file_offset + size]
    raise ValueError(f"RVA 0x{rva:X} is not backed by a PE section")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    args = parser.parse_args()

    image = args.executable.read_bytes()
    pe_sections = sections(image)
    results = {}
    for version, sites in MANIFESTS.items():
        mismatches = []
        for name, rva, expected_hex in sites:
            expected = bytes.fromhex(expected_hex)
            actual = rva_bytes(image, pe_sections, rva, len(expected))
            if actual != expected:
                mismatches.append((name, rva, expected, actual))
        results[version] = mismatches

    matches = [version for version, mismatches in results.items() if not mismatches]
    if matches:
        for version in matches:
            print(f"PASS: all {len(MANIFESTS[version])} Starfield {version} patch spans match")
        return 0

    print("FAILED: executable does not match a supported BA2LimitSF manifest")
    for version, mismatches in results.items():
        print(f"  {version}: {len(mismatches)}/{len(MANIFESTS[version])} spans differ")
        for name, rva, expected, actual in mismatches[:3]:
            print(f"    MISMATCH 0x{rva:X} {name}")
            print(f"      expected: {expected.hex(' ').upper()}")
            print(f"      actual:   {actual.hex(' ').upper()}")
    return 1


if __name__ == "__main__":
    sys.exit(main())
