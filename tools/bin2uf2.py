#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Convert a raw firmware .bin into a .uf2 file for the UF2 bootloader.

Usage: bin2uf2.py <input.bin> <output.uf2> [--base 0x2000] [--family 0x68ed2b88]

The defaults match the Adafruit SAMD21 UF2 bootloader (application at 0x2000).
Format: https://github.com/microsoft/uf2
"""

import argparse
import struct

UF2_MAGIC_START0 = 0x0A324655
UF2_MAGIC_START1 = 0x9E5D5157
UF2_MAGIC_END = 0x0AB16F30
UF2_FLAG_FAMILY_ID = 0x00002000
PAYLOAD = 256


def convert(data: bytes, base: int, family: int) -> bytes:
    blocks = [data[i:i + PAYLOAD] for i in range(0, len(data), PAYLOAD)]
    out = bytearray()
    for index, chunk in enumerate(blocks):
        header = struct.pack(
            "<IIIIIIII",
            UF2_MAGIC_START0,
            UF2_MAGIC_START1,
            UF2_FLAG_FAMILY_ID,
            base + index * PAYLOAD,
            PAYLOAD,
            index,
            len(blocks),
            family,
        )
        body = chunk.ljust(476, b"\x00")
        out += header + body + struct.pack("<I", UF2_MAGIC_END)
    return bytes(out)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("input")
    parser.add_argument("output")
    parser.add_argument("--base", type=lambda s: int(s, 0), default=0x2000)
    parser.add_argument("--family", type=lambda s: int(s, 0), default=0x68ED2B88)
    args = parser.parse_args()
    with open(args.input, "rb") as f:
        data = f.read()
    with open(args.output, "wb") as f:
        f.write(convert(data, args.base, args.family))
    print(f"Wrote {args.output} ({len(data)} bytes of firmware)")


if __name__ == "__main__":
    main()
