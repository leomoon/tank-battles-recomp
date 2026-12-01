#!/usr/bin/env python3
"""Mach-O tooling for the relocatable macOS runtime bundle.

stage   copy the dynamic libraries a development machine provides (SDL2,
        glslang, the Vulkan loader, MoltenVK) into a relocatable prefix: ids
        become @rpath/NAME, links between them @loader_path, and each file is
        ad-hoc signed again, since arm64 refuses to load an altered unsigned file.
verify  prove a directory tree resolves only bundled or system libraries, is
        arm64 only, and report the highest macOS version any file requires.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

SYSTEM_PREFIXES = ("/usr/lib/", "/System/Library/")
MACHO_MAGICS = {b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"}

# The libraries the player needs at run time, by Homebrew formula.
DEFAULT_FORMULAE = {
    "sdl2-compat": ["libSDL2-2.0.0.dylib"],
    "sdl3": ["libSDL3.dylib"],        # sdl2-compat loads exactly this name at run time
    "glslang": ["libglslang.16.dylib", "libSPIRV.16.dylib", "libglslang-default-resource-limits.16.dylib"],
    "vulkan-loader": ["libvulkan.1.dylib"],
    "molten-vk": ["libMoltenVK.dylib"],
}
STATIC_ARCHIVES = {"spirv-cross": ["libspirv-cross-c.a", "libspirv-cross-msl.a", "libspirv-cross-glsl.a",
                                   "libspirv-cross-hlsl.a", "libspirv-cross-cpp.a", "libspirv-cross-reflect.a",
                                   "libspirv-cross-util.a", "libspirv-cross-core.a"]}


def run(*command) -> str:
    return subprocess.run([str(c) for c in command], capture_output=True, text=True, check=True).stdout


def is_macho(path: Path) -> bool:
    try:
        with path.open("rb") as handle:
            return handle.read(4) in MACHO_MAGICS
    except OSError:
        return False


def architectures(path: Path) -> list[str]:
    return run("lipo", "-archs", path).split()


def minimum_os(path: Path) -> str | None:
    match = re.search(r"minos\s+(\S+)", run("vtool", "-show-build", path))
    return match.group(1) if match else None


def linked_libraries(path: Path) -> list[str]:
    lines = run("otool", "-L", path).splitlines()[1:]
    return [line.split()[0] for line in lines if line.strip()]


def rpaths(path: Path) -> list[str]:
    out = run("otool", "-l", path).splitlines()
    return [out[i + 2].split()[1] for i, line in enumerate(out) if line.strip() == "cmd LC_RPATH"]


def version_key(text: str) -> tuple[int, ...]:
    return tuple(int(part) for part in text.split("."))


def brew_prefix(formula: str) -> Path:
    return Path(run("brew", "--prefix", formula).strip())


def resign(path: Path) -> None:
    subprocess.run(["codesign", "--force", "--sign", "-", str(path)], check=True, capture_output=True)


def resolve_reference(reference: str, origin: Path, origin_rpaths: list[str]) -> Path | None:
    if reference.startswith("@rpath/"):
        for rpath in origin_rpaths:
            base = Path(rpath.replace("@loader_path", str(origin.parent)).replace("@executable_path", str(origin.parent)))
            if (base / reference[7:]).exists():
                return (base / reference[7:]).resolve()
        return None
    if reference.startswith("@loader_path/"):
        return (origin.parent / reference[13:]).resolve()
    return Path(reference).resolve() if Path(reference).exists() else None


def stage(output: Path, formulae=DEFAULT_FORMULAE) -> dict:
    """Copy the seeds and everything they link outside the system, then relocate them."""
    lib = output / "lib"
    lib.mkdir(parents=True)
    queue = []   # (real file, name to give it in the bundle)
    for formula, names in formulae.items():
        for name in names:
            queue.append(((brew_prefix(formula) / "lib" / name).resolve(), name))
    copied: dict[str, Path] = {}       # bundle name -> staged file
    originals: dict[str, Path] = {}    # bundle name -> real source
    chosen: dict[Path, str] = {}       # real source -> bundle name (one copy per real file)
    while queue:
        source, name = queue.pop(0)
        if source in chosen:
            continue
        chosen[source] = name
        destination = lib / name
        shutil.copyfile(source, destination)
        destination.chmod(0o755)
        copied[name], originals[name] = destination, source
        for reference in linked_libraries(source):
            if reference.startswith(SYSTEM_PREFIXES) or source.name == Path(reference).name:
                continue
            found = resolve_reference(reference, source, rpaths(source))
            if not found:
                raise ValueError(f"{source}: cannot locate {reference}")
            queue.append((found, Path(reference).name))
    for formula, names in STATIC_ARCHIVES.items():
        for name in names:
            shutil.copyfile(brew_prefix(formula) / "lib" / name, lib / name)
    for name, path in copied.items():
        subprocess.run(["install_name_tool", "-id", f"@rpath/{name}", str(path)], check=True, capture_output=True)
        for reference in linked_libraries(originals[name]):
            if reference.startswith(SYSTEM_PREFIXES) or originals[name].name == Path(reference).name:
                continue
            target = chosen[resolve_reference(reference, originals[name], rpaths(originals[name]))]
            subprocess.run(["install_name_tool", "-change", reference, f"@loader_path/{target}", str(path)],
                           check=True, capture_output=True)
        for rpath in rpaths(path):
            subprocess.run(["install_name_tool", "-delete_rpath", rpath, str(path)], check=True, capture_output=True)
        resign(path)
    icd = output / "share/vulkan/icd.d"
    icd.mkdir(parents=True)
    # MoltenVK's driver description names the bundled library relative to itself.
    (icd / "MoltenVK_icd.json").write_text(json.dumps(
        {"file_format_version": "1.0.0", "ICD": {"library_path": "../../../lib/libMoltenVK.dylib", "api_version": "1.4.0"}},
        indent=2) + "\n")
    include = output / "include"
    include.mkdir()
    shutil.copytree(brew_prefix("sdl2-compat") / "include/SDL2", include / "SDL2")
    report = verify(output)
    (output / "deps.json").write_text(json.dumps(
        {"schema": 1, "platform": "macos-arm64", "libraries": sorted(copied), "minimum_macos": report["minimum_macos"]},
        indent=2) + "\n")
    return report


def relocate_executable(path: Path, library_names: set[str], rpath: str) -> None:
    """Point a development-built executable at the bundle's copies of its libraries."""
    for reference in linked_libraries(path):
        name = Path(reference).name
        if name in library_names and not reference.startswith(SYSTEM_PREFIXES):
            subprocess.run(["install_name_tool", "-change", reference, f"@rpath/{name}", str(path)],
                           check=True, capture_output=True)
    for existing in rpaths(path):
        subprocess.run(["install_name_tool", "-delete_rpath", existing, str(path)], check=True, capture_output=True)
    subprocess.run(["install_name_tool", "-add_rpath", rpath, str(path)], check=True, capture_output=True)
    resign(path)


def verify(root: Path, deployment_target: str | None = None) -> dict:
    """Every Mach-O under root: arm64 only, closed over the tree plus system libraries."""
    root = root.resolve()
    macho = [p for p in sorted(root.rglob("*")) if p.is_file() and not p.is_symlink() and is_macho(p)]
    provided = {p.name for p in macho}
    minimum = "0"
    problems = []
    for path in macho:
        relative = path.relative_to(root).as_posix()
        if architectures(path) != ["arm64"]:
            problems.append(f"{relative}: architectures {architectures(path)}, need arm64 only")
        minos = minimum_os(path)
        if minos and version_key(minos) > version_key(minimum):
            minimum = minos
        if deployment_target and minos and version_key(minos) > version_key(deployment_target):
            problems.append(f"{relative}: requires macOS {minos}, above deployment target {deployment_target}")
        for reference in linked_libraries(path):
            if reference.startswith(SYSTEM_PREFIXES) or Path(reference).name == path.name and reference.startswith("@rpath"):
                continue
            name = Path(reference).name
            if reference.startswith(("@rpath/", "@loader_path/", "@executable_path/")) and name in provided:
                continue
            problems.append(f"{relative}: depends on {reference}, which is neither bundled nor a system library")
        for rpath in rpaths(path):
            if rpath.startswith("/"):
                problems.append(f"{relative}: absolute runpath {rpath}")
    if problems:
        raise ValueError("Mach-O closure check failed:\n  " + "\n  ".join(problems))
    return {"files": len(macho), "minimum_macos": minimum}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    s = sub.add_parser("stage")
    s.add_argument("output", type=Path)
    v = sub.add_parser("verify")
    v.add_argument("root", type=Path)
    v.add_argument("--deployment-target")
    args = parser.parse_args()
    try:
        report = stage(args.output) if args.command == "stage" else verify(args.root, args.deployment_target)
    except (ValueError, subprocess.CalledProcessError) as error:
        print(error, file=sys.stderr)
        return 1
    print(json.dumps(report))
    return 0


if __name__ == "__main__":
    sys.exit(main())
