"""Assemble the movable private player folder from a finished setup.

    <output>/
      Play Tank Battles[.exe]     launcher (launcher/play_tank_battles.cpp)
      player/TankBattlesRecomp    the locally built executable
      player/manifest.json        what this folder's builds own, with SHA-256
      game/                       installed content, plus saves and settings.ini
      online/, logs/              optional RPCN profiles and session logs

Only files listed in the manifest are replaced or removed by a later build.
Saves, settings (including the F4 FXAA choice), online profiles and logs are
never touched. Replacements are staged first, so an interrupted update leaves
the previous files usable and the next build completes it. Compilers,
translations and build caches stay in the workspace.
"""
from __future__ import annotations

from datetime import datetime, timezone
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from install_layout import sha256

MANIFEST = "player/manifest.json"
FORMAT = 1
TITLE = "game/dev_hdd0/game/NPUB30154"
EXDATA = "game/dev_hdd0/home/00000001/exdata"
# Decrypted asset caches are rebuilt at first launch; locks are transient.
CACHE_SUFFIXES = (".dec", ".dec.complete", ".dec.lock", ".lock")
# User state an explicit migration may copy from an older game folder.
MIGRATED = ("dev_hdd0/home/00000001/savedata", "dev_hdd0/home/00000001/trophy", "settings.ini")


def executable_name(name: str) -> str:
    return name + (".exe" if os.name == "nt" else "")


MACOS = sys.platform == "darwin"
APP_LAUNCHER = "Contents/MacOS/Play Tank Battles"
APP_MANIFEST = "Contents/player-manifest.json"
DATA_MANIFEST = "player-data-manifest.json"
APP_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Tank Battles</string>
<key>CFBundleDisplayName</key><string>Tank Battles</string>
<key>CFBundleIdentifier</key><string>to.lmx.play.tank-battles</string>
<key>CFBundleExecutable</key><string>Play Tank Battles</string>
<key>CFBundleIconFile</key><string>AppIcon</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.1.0</string>
<key>CFBundleVersion</key><string>0.1.0</string>
<key>LSMinimumSystemVersion</key><string>{minimum}</string>
<key>LSApplicationCategoryType</key><string>public.app-category.games</string>
<key>NSHighResolutionCapable</key><true/>
<key>NSSupportsAutomaticGraphicsSwitching</key><true/>
</dict></plist>
"""


def is_app(output: Path) -> bool:
    """A macOS player is an .app paired with a portable sibling .data directory."""
    return MACOS and Path(output).suffix == ".app"


def data_root(app: Path) -> Path:
    """Where an .app keeps game content, saves, settings, accounts and logs (never inside the bundle)."""
    return Path(app).with_suffix(".data")


def launcher_name() -> str:
    return executable_name("Play Tank Battles")


def launcher_path(output: Path) -> Path:
    """The program that starts the player: inside an .app, or beside player/ in a plain folder."""
    return Path(output) / (APP_LAUNCHER if is_app(output) else launcher_name())


def build_outputs(build_dir: Path, multi_config: bool, app: bool = False) -> dict[str, Path]:
    build_dir = Path(build_dir) / ("Release" if multi_config else "")
    if app:
        outputs = {"Contents/MacOS/player/TankBattlesRecomp": build_dir / "TankBattlesRecomp",
                   APP_LAUNCHER: build_dir / "PlayTankBattles"}
        # The consumer build stages the runtime's libraries and driver description beside the build folder.
        staged = build_dir.parent
        for path in sorted((staged / "Frameworks").glob("*.dylib")):
            outputs[f"Contents/Frameworks/{path.name}"] = path
        driver = staged / "Resources/vulkan/icd.d/MoltenVK_icd.json"
        if driver.is_file():
            outputs["Contents/Resources/vulkan/icd.d/MoltenVK_icd.json"] = driver
        if not any(name.startswith("Contents/Frameworks/") for name in outputs):
            raise ValueError("The build has no bundled runtime libraries to put in the app; build with the builder's runtime bundle.")
    else:
        outputs = {f"player/{executable_name('TankBattlesRecomp')}": build_dir / executable_name("TankBattlesRecomp"),
                   launcher_name(): build_dir / executable_name("PlayTankBattles")}
        if os.name == "nt" and (build_dir / "SDL3.dll").is_file():
            for name in ("SDL2.dll", "SDL3.dll"):
                outputs[name] = build_dir / name
                outputs[f"player/{name}"] = build_dir / name
        if sys.platform.startswith("linux") and (build_dir / "lib/libSDL3.so.0").is_file():
            for name in ("libSDL2-2.0.so.0", "libSDL3.so.0"):
                outputs[f"lib/{name}"] = build_dir / "lib" / name
        if MACOS:
            # A plain folder carries its libraries beside player/ and the launcher.
            staged = build_dir.parent
            for path in sorted((staged / "Frameworks").glob("*.dylib")):
                outputs[f"Frameworks/{path.name}"] = path
            driver = staged / "Resources/vulkan/icd.d/MoltenVK_icd.json"
            if driver.is_file():
                outputs["Resources/vulkan/icd.d/MoltenVK_icd.json"] = driver
    missing = [str(path) for path in outputs.values() if not path.is_file()]
    if missing:
        raise ValueError(f"The build did not produce {missing[0]}; run setup again.")
    return outputs


def content_files(title: Path, exdata: Path, title_id: str) -> dict[str, Path]:
    if not (title / "USRDIR/EBOOT.elf").is_file() or not (title / "PARAM.SFO").is_file():
        raise ValueError(f"The imported game is incomplete in {title}; run setup again.")
    files = {}
    for path in sorted(title.rglob("*")):
        if path.is_file() and not path.name.endswith(CACHE_SUFFIXES):
            files[f"{TITLE}/{path.relative_to(title).as_posix()}"] = path
    if exdata.is_dir():
        for path in sorted(exdata.iterdir()):
            if path.is_file() and title_id in path.name and not path.name.endswith(CACHE_SUFFIXES):
                files[f"{EXDATA}/{path.name}"] = path
    return files


def manifest_path(output: Path) -> str:
    return APP_MANIFEST if is_app(output) else MANIFEST


def read_manifest(output: Path, manifest_name: str | None = None) -> dict | None:
    path = output / (manifest_name or manifest_path(output))
    if not path.is_file():
        return None
    manifest = json.loads(path.read_text())
    if manifest.get("format") != FORMAT:
        raise ValueError(f"{output} was made by a different builder version; choose a new folder")
    return manifest


def check_output(output: Path, manifest_name: str | None = None) -> dict | None:
    """Refuse to mix the player into a folder that holds anything else."""
    manifest = read_manifest(output, manifest_name) if output.exists() else None
    if is_app(output):
        return manifest   # The data folder is checked on its own when it is assembled.
    if manifest is None and output.exists() and any(output.iterdir()):
        raise ValueError(f"{output} is not empty and is not a Tank Battles player folder. Choose a new or empty folder.")
    return manifest


def migrate(source_game: Path, output: Path, log=print) -> list[str]:
    """Copy saves/settings from an older game folder, never overwriting anything."""
    copied = []
    for relative in MIGRATED:
        source, target = Path(source_game) / relative, output / "game" / relative
        if not source.exists() or target.exists():
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        if source.is_dir():
            shutil.copytree(source, target)
        else:
            shutil.copy2(source, target)
        copied.append(relative)
        log(f"[player] Copied {relative} from {source_game}")
    return copied


def assemble(output: Path, sources: dict[str, Path], identity: dict, log=print, manifest_name: str | None = None,
             directories: tuple[str, ...] = ("online", "logs", "game/dev_hdd1")) -> dict:
    output = Path(output).resolve()
    manifest_name = manifest_name or manifest_path(output)
    previous = check_output(output, manifest_name)
    output.mkdir(parents=True, exist_ok=True)
    files = {}
    with tempfile.TemporaryDirectory(prefix=".staging-", dir=output) as temporary:
        staging = Path(temporary)
        changed = []
        for name, source in sources.items():
            digest = sha256(source)
            target = output / name
            files[name] = digest
            if previous and previous["files"].get(name) == digest and target.is_file() and sha256(target) == digest:
                continue   # Unchanged content is not copied again.
            staged = staging / name
            staged.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, staged)
            if sha256(staged) != digest:
                raise ValueError(f"{source} changed while the player folder was being assembled; run setup again.")
            changed.append(name)
        # Everything is staged before the first replacement.
        for name in changed:
            target = output / name
            target.parent.mkdir(parents=True, exist_ok=True)
            os.replace(staging / name, target)
    for name in (previous or {}).get("files", {}):
        if name not in files:
            (output / name).unlink(missing_ok=True)
    for directory in directories:
        (output / directory).mkdir(parents=True, exist_ok=True)
    manifest = dict(format=FORMAT, kind="tank-battles-player", built_utc=datetime.now(timezone.utc).isoformat(),
                    files=files, **identity)
    path = output / manifest_name
    temporary = path.with_name(".manifest.json.tmp")
    temporary.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    os.replace(temporary, path)
    log(f"[player] {'Updated' if previous else 'Created'} {output}")
    return manifest


def assemble_app(app: Path, sources: dict[str, Path], content: dict[str, Path], identity: dict,
                 minimum_macos: str, log=print) -> dict:
    """Tank Battles.app (executables, libraries) plus a portable sibling data folder.

    Content, saves, settings, accounts and logs are written during play, so they stay out of
    the bundle: its signature remains valid and it can be moved or replaced freely."""
    app = Path(app).resolve()
    data = data_root(app)
    check_output(data, DATA_MANIFEST)   # Validate before replacing any application files.
    manifest = assemble(app, sources, identity, log, APP_MANIFEST, directories=())
    contents = app / "Contents"
    (contents / "Resources").mkdir(parents=True, exist_ok=True)
    (contents / "Info.plist").write_text(APP_PLIST.format(minimum=minimum_macos))
    from app_icon import write_icns
    with tempfile.TemporaryDirectory() as work:
        write_icns(contents / "Resources/AppIcon.icns", Path(work))
    assemble(data, content, identity, log, DATA_MANIFEST)
    # A local, ad-hoc seal: it lets Gatekeeper-free local launches validate the bundle. A
    # distributed player would need a Developer ID signature and notarization instead.
    result = subprocess.run(["codesign", "--force", "--deep", "--sign", "-", str(app)], capture_output=True, text=True)
    if result.returncode:
        raise ValueError("Signing the app failed: " + result.stderr.strip())
    log(f"[player] Signed {app.name} locally; game data is in {data}")
    return manifest


def default_output() -> Path:
    if MACOS:
        return Path.home() / "Games" / "Tank Battles Recomp.app"
    base = Path(os.environ.get("USERPROFILE") or Path.home()) if os.name == "nt" else Path.home()
    return base / "Games" / "Tank Battles Recomp"
