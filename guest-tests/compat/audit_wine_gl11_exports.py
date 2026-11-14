#!/usr/bin/env python3
"""Compare Wine's required GL 1.1 exports with a built guest thunk."""
import argparse
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("library", type=Path)
    parser.add_argument("--nm", default="llvm-nm")
    args = parser.parse_args()
    required = (Path(__file__).with_name("wine_gl11_required.txt").read_text().splitlines())
    if len(required) != 336 or len(set(required)) != len(required):
        raise SystemExit("Invalid Wine GL 1.1 inventory")
    result = subprocess.run([args.nm, "-D", "--defined-only", str(args.library)],
                            check=True, capture_output=True, text=True)
    exported = {line.split()[-1].split("@")[0] for line in result.stdout.splitlines() if line.split()}
    missing = [name for name in required if name not in exported]
    print(f"{args.library}: {len(required) - len(missing)}/{len(required)} exported")
    if missing:
        print("Missing: " + ", ".join(missing))
        raise SystemExit(1)


if __name__ == "__main__":
    main()
