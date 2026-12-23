#!/usr/bin/env python3
"""Restore the three gallery image arrays from their verified RGB565 bytes."""
import argparse
import hashlib
import json
from pathlib import Path

ASSETS = Path(__file__).resolve().parents[1] / "assets"


def generate(destination: Path) -> None:
    manifest = json.loads((ASSETS / "manifest.json").read_text())
    destination.mkdir(parents=True, exist_ok=True)
    for symbol, info in manifest.items():
        data = (ASSETS / info["file"]).read_bytes()
        size = info["width"] * info["height"] * 2
        if len(data) != size or len(data) != info["bytes"]:
            raise ValueError(f"{symbol}: incorrect RGB565 image size")
        if hashlib.sha256(data).hexdigest() != info["sha256"]:
            raise ValueError(f"{symbol}: image checksum mismatch")
        lines = [
            "  " + ", ".join(f"0x{byte:02X}" for byte in data[i:i+16]) + ","
            for i in range(0, len(data), 16)
        ]
        source = (
            "/* Generated from the original RGB565 gallery bytes. */\n"
            f"const unsigned char {symbol}[{len(data)}] = {{\n"
            + "\n".join(lines)
            + "\n};\n"
        )
        (destination / f"{symbol}.c").write_text(source, encoding="utf-8")
        print(f"Generated {symbol}.c ({len(data)} bytes; SHA-256 verified)")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="target directory for the three C files")
    args = parser.parse_args()
    generate(args.output)


if __name__ == "__main__":
    main()
