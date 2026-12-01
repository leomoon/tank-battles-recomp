#!/usr/bin/env python3
"""Check or install the Homebrew packages the macOS development build needs.

    python3 scripts/macos_dev_deps.py check [--strict]
    python3 scripts/macos_dev_deps.py install

The pinned versions in ci/macos/dev-dependencies.json are the ones the port was
verified against. Homebrew installs the current formula, so a different version
is reported (an error with --strict) rather than silently accepted.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import platform
import shutil
import subprocess
import sys

MANIFEST = Path(__file__).resolve().parents[1] / "ci/macos/dev-dependencies.json"


def installed_versions(brew: str, formulae) -> dict[str, list[str]]:
    result = subprocess.run([brew, "list", "--versions", *formulae], capture_output=True, text=True)
    versions = {}
    for line in result.stdout.splitlines():
        name, *found = line.split()
        versions[name] = found
    return versions


def check(manifest: dict, brew: str, strict: bool) -> int:
    wanted = manifest["formulae"]
    have = installed_versions(brew, wanted)
    problems = 0
    for formula, version in wanted.items():
        found = have.get(formula)
        if not found:
            print(f"missing   {formula} (pinned {version})")
            problems += 1
        elif not any(v == version or v.startswith(version + "_") for v in found):
            print(f"version   {formula}: have {', '.join(found)}, verified {version}")
            problems += strict
        else:
            print(f"ok        {formula} {version}")
    return 1 if problems else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("action", choices=("check", "install"))
    parser.add_argument("--strict", action="store_true", help="treat a version other than the verified one as an error")
    args = parser.parse_args()
    if sys.platform != "darwin" or platform.machine() != "arm64":
        print("This is for native Apple Silicon macOS only.", file=sys.stderr)
        return 2
    brew = shutil.which("brew") or "/opt/homebrew/bin/brew"
    if not Path(brew).exists():
        print("Homebrew was not found. Install it from https://brew.sh, then rerun.", file=sys.stderr)
        return 2
    manifest = json.loads(MANIFEST.read_text())
    if args.action == "install":
        subprocess.run([brew, "install", *manifest["formulae"]], check=True)
    return check(manifest, brew, args.strict)


if __name__ == "__main__":
    sys.exit(main())
