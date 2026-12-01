#!/usr/bin/env python3
"""The macOS Vulkan path must fail loudly, never continue in a black window.

Runs the real-window fixture with a missing loader, a missing MoltenVK driver
and an unusable forced device. Each must exit non-zero with an actionable
message. Needs the fixture built (vulkan_window) and a desktop session.
"""
import argparse
import os
import subprocess
import sys

CASES = [
    ("missing loader", {"TB_VULKAN_LIBRARY": "/nonexistent/libvulkan.dylib"},
     ["no usable Vulkan loader or MoltenVK on macOS", "TB_VULKAN_LIBRARY"]),
    ("missing driver", {"VK_DRIVER_FILES": "/nonexistent/MoltenVK_icd.json"},
     ["vkCreateInstance failed", "MoltenVK"]),
    ("unusable device", {"PS3RECOMP_VK_DEVICE": "9"},
     ["PS3RECOMP_VK_DEVICE=9 is not a usable device"]),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", help="path of the vulkan_window executable")
    args = parser.parse_args()
    failures = []
    for name, env, expected in CASES:
        run = subprocess.run([args.fixture], env={**os.environ, **env}, capture_output=True, text=True, timeout=90)
        output = run.stdout + run.stderr
        problems = []
        if run.returncode == 0:
            problems.append("exited successfully")
        if "PASS: real window presents" in output:
            problems.append("kept presenting")
        problems += [f"missing message {text!r}" for text in expected if text not in output]
        print(("FAIL" if problems else "PASS") + f": {name}" + (": " + "; ".join(problems) if problems else ""))
        if problems:
            failures.append(name)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
