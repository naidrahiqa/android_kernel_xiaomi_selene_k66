#!/usr/bin/env python3
"""Check every external fixup used by the two pinned stock DTBO entries."""

import argparse
from pathlib import Path
import subprocess


CONTRACT = Path(__file__).with_name("selene-stock-dtbo.symbols")


def symbols():
    names = [line for line in CONTRACT.read_text().splitlines() if line and not line.startswith("#")]
    if len(names) != 59 or len(set(names)) != 59:
        raise ValueError("The stock contract must contain all 59 unique fixup names")
    return names


def verify(dtb):
    for name in symbols():
        result = subprocess.run(["fdtget", "-t", "s", str(dtb), "/__symbols__", name],
                                text=True, capture_output=True)
        if result.returncode or not result.stdout.strip().startswith("/"):
            raise ValueError(f"Stock DTBO fixup missing from base: {name}")
        path = result.stdout.strip()
        result = subprocess.run(["fdtget", "-p", str(dtb), path], capture_output=True)
        if result.returncode:
            raise ValueError(f"Dangling stock DTBO symbol: {name} -> {path}")
    print("All 59 stock DTBO fixup symbols resolve to existing base nodes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dtb", type=Path)
    verify(parser.parse_args().dtb)
