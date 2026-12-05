"""Check a downloaded, extracted builder on a clean machine, without game files.

Run with the builder's own Python, ideally with networking disabled and PATH
limited to the operating system:

    <builder>/toolchain/python/bin/python3 -E -s -B <builder>/scripts/verify_builder.py --work DIR

It verifies the builder's files, translates a synthetic PPU program, builds a
player and launcher with only the packaged toolchain, assembles a player
folder, then starts the launcher offline (the synthetic title runs until the
graphics device is needed) and checks the account interface and window.
"""
from __future__ import annotations

import argparse
import contextlib
import io
import json
import shutil
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
import port  # noqa: E402
import setup_engine  # noqa: E402
import player_folder  # noqa: E402
from install_layout import Layout, Toolchain  # noqa: E402
from toolchain_probe import verify as verify_toolchain  # noqa: E402
from synthetic_content import write_sfo  # noqa: E402


def synthetic_title(work: Path) -> Path:
    """A game-free PPU program installed where setup would put a title."""
    title = work / "workspace/game/dev_hdd0/game/NPUB30154"
    (title / "USRDIR").mkdir(parents=True, exist_ok=True)
    elf = title / "USRDIR/EBOOT.elf"
    subprocess.run([sys.executable, str(port.ROOT / "external/ps3recomp/tools/make_smoke_elf.py"), "--out", str(elf),
                    "--header", str(work / "smoke-header.h")], check=True, capture_output=True)
    write_sfo(title / "PARAM.SFO", title_id="NPUB30154", category="HG")
    return elf


def build(work: Path, elf: Path, output: Path) -> Path:
    import argparse as parsing
    config = port.LAYOUT.load_config("config.toml")
    args = parsing.Namespace(elf=str(elf), restart=False, build_dir=None, jobs=None, build_type="Release", backend="auto",
                             cmake="cmake", ninja="ninja", cmake_args=[], runtime_bundle=None, runtime_source=None,
                             toolchain=None, sdk=None, recomp_dir=None, analyze_only=False, import_only=False,
                             check=False)

    def synthetic(args, config, reporter):
        from setup_inputs import require_valid
        from setup_pipeline import player_executable, run_pipeline
        reporter.stage("inputs", "started")
        checks = port.setup_tools(args) + [setup_engine.check_resources(),
                                           setup_engine.check_space(port.LAYOUT.workspace, config)]
        args.jobs = setup_engine.bounded_jobs(None, setup_engine.COMPILE_JOB_MB)
        require_valid(checks)
        reporter.stage("inputs", "done")
        run_pipeline(args, config, port.resolve, port.prepare, port.configure, port.build, notify=reporter.stage)
        build_dir = port.resolve(config["paths"]["build"])
        reporter.stage("assemble", "started")
        sources = player_folder.build_outputs(build_dir, args.multi_config)   # a plain folder, not an .app
        sources.update(player_folder.content_files(port.resolve(config["paths"]["vfs_root"]),
                                                   port.resolve(config["paths"]["hdd0_root"]) / "home/00000001/exdata",
                                                   "NPUB30154"))
        player_folder.assemble(output, sources, {"source_commit": port.LAYOUT.source_commit()})
        reporter.stage("assemble", "done")
        return player_executable(build_dir, args)

    stream = io.StringIO()
    reporter = setup_engine.JsonReporter(setup_engine.log_path(port.LAYOUT.workspace), stream=stream)
    status = setup_engine.run(args, config, reporter, setup=synthetic)
    events = [line for line in stream.getvalue().splitlines() if '"stage"' in line or '"result"' in line]
    print("\n".join(events))
    if status:
        log_tail = reporter.log_path.read_text(encoding="utf-8", errors="replace").splitlines()[-80:]
        print("\n".join(log_tail), file=sys.stderr)
        raise SystemExit(f"Packaged synthetic build failed (status {status}); see {reporter.log_path}")
    return player_folder.launcher_path(output)


def verify_played(folder: Path, result: subprocess.CompletedProcess, expected_display: str) -> None:
    logs = sorted((folder / "logs").glob("session-*.log"))
    text = logs[-1].read_text(errors="replace") if logs else ""
    if "[milestone] first guest dispatch" not in text or expected_display not in text:
        raise SystemExit(f"The synthetic player did not apply the saved display settings "
                         f"(exit {result.returncode}):\n"
                         f"{text[-4000:] if logs else 'no session log'}\n{result.stdout}{result.stderr}")


def display_preferences(launcher: Path, environment: dict, window_driver: str) -> None:
    folder = launcher.parent
    settings = folder / "game/settings.ini"
    settings.write_text("antialiasing = 1\noverlay = 1\nwindow_width = 1100\nwindow_height = 700\n")
    preserved = {"antialiasing": 1, "overlay": 1, "window_width": 1100, "window_height": 700}

    def scenario(name):
        result = subprocess.run([str(launcher)], capture_output=True, encoding="utf-8", errors="replace",
                                env=dict(environment, SDL_VIDEODRIVER=window_driver,
                                         TB_LAUNCHER_DISPLAY_SMOKE=name,
                                         SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT="0x0000/0x0000"), timeout=120)
        if "Display smoke did not complete" in result.stderr:
            raise SystemExit(f"Launcher display navigation failed ({name}): {result.stderr}")
        return result

    def check(expected):
        values = dict(line.split("=", 1) for line in settings.read_text().splitlines() if "=" in line)
        values = {key.strip(): int(value) for key, value in values.items()}
        if values != preserved | expected:
            raise SystemExit(f"Unexpected saved display settings: {values}")

    started = time.monotonic()
    result = scenario("save")
    check({"fullscreen": 1, "render_scale": 150, "window_preset": 0})
    verify_played(folder, result, "[display preferences] mode=borderless render_scale=150% window_preset=0x0")
    saved = settings.read_bytes()
    cancelled = scenario("cancel")
    if cancelled.returncode or settings.read_bytes() != saved:
        raise SystemExit(f"Cancel changed the saved settings: {cancelled.stdout}{cancelled.stderr}")
    defaults = scenario("defaults")
    if defaults.returncode:
        raise SystemExit(f"Restore defaults failed: {defaults.stdout}{defaults.stderr}")
    check({"fullscreen": 0, "render_scale": 100, "window_preset": 0})
    result = scenario("preset")
    check({"fullscreen": 0, "render_scale": 200, "window_preset": 720})
    verify_played(folder, result, "[display preferences] mode=windowed render_scale=200% window_preset=1280x720")
    for percent, method in ((50, "scale-"), (75, "pad-scale-")):
        result = scenario(method + str(percent))
        check({"fullscreen": 0, "render_scale": percent, "window_preset": 0})
        verify_played(folder, result, f"[display preferences] mode=windowed render_scale={percent}% window_preset=0x0")
        saved = settings.read_bytes()
        # Relaunch the same assembled player without rebuilding translation.
        replay = subprocess.run([str(launcher), "--offline"], capture_output=True, encoding="utf-8", errors="replace",
                                env=environment, timeout=120)
        verify_played(folder, replay, f"[display preferences] mode=windowed render_scale={percent}% window_preset=0x0")
        if settings.read_bytes() != saved:
            raise SystemExit(f"Player launch changed saved {percent}% settings")
    print(f"[verify] launcher saved, cancelled and restored display settings and started players with "
          f"borderless/150%, windowed/200%, saved 50% and controller-selected 75% preferences ({time.monotonic() - started:.1f}s)")


def launch(launcher: Path, window_driver: str = "dummy") -> None:
    folder = launcher.parent
    environment = {key: os.environ[key] for key in ("SYSTEMROOT", "WINDIR", "TEMP", "TMP", "HOME", "USERPROFILE",
                                                    "LOCALAPPDATA", "APPDATA", "XDG_RUNTIME_DIR",
                                                    "DISPLAY", "XAUTHORITY", "WAYLAND_DISPLAY") if key in os.environ}
    environment.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", PATH=os.defpath)
    status = subprocess.run([str(launcher), "--account", "status"], capture_output=True,
                            encoding="utf-8", errors="replace", env=environment, timeout=60)
    if status.returncode or "active=" not in status.stdout:
        raise SystemExit(f"Launcher account interface failed: {status.stdout}{status.stderr}")
    shots = folder.parent / "launcher-screens"
    shots.mkdir(exist_ok=True)
    window = subprocess.run([str(launcher)], capture_output=True, encoding="utf-8", errors="replace", timeout=60,
                            env=dict(environment, SDL_VIDEODRIVER=window_driver, TB_LAUNCHER_UI_SMOKE=str(shots)))
    drawn = len(list(shots.glob("screen-*.bmp")))
    if window.returncode or drawn != 7:
        raise SystemExit(f"Launcher captured {drawn}/7 screens (exit {window.returncode}): {window.stdout}{window.stderr}")
    if f"[launcher] SDL video driver: {window_driver}" not in window.stderr:
        raise SystemExit(f"Launcher did not use the requested {window_driver} backend: {window.stderr}")
    print(f"[verify] launcher rendered all seven screens using {window_driver}")
    display_preferences(launcher, environment, window_driver)


def audit_player(launcher: Path, source: str) -> None:
    folder = launcher.parent
    manifest = player_folder.read_manifest(folder)
    expected = {
        launcher.name,
        "player/" + player_folder.executable_name("TankBattlesRecomp"),
        player_folder.TITLE + "/PARAM.SFO",
        player_folder.TITLE + "/USRDIR/EBOOT.elf",
    }
    # The release SDL driver is shared. These are part of the installed player,
    # not unexpected build products. Keep an exact list so extra DLLs/ELFs still
    # fail the clean-download audit.
    if sys.platform == "win32":
        expected |= {"SDL2.dll", "SDL3.dll", "player/SDL2.dll", "player/SDL3.dll"}
    elif sys.platform.startswith("linux"):
        expected |= {"lib/libSDL2-2.0.so.0", "lib/libSDL3.so.0"}
    # macOS players carry their libraries and driver description beside player/.
    expected |= {name for name in manifest["files"] if name.startswith(("Frameworks/", "Resources/"))} if manifest else set()
    actual = {path.relative_to(folder).as_posix() for path in folder.rglob("*") if path.is_file()}
    if not manifest or manifest.get("source_commit") != source:
        raise SystemExit("Installed player provenance does not match the builder")
    if set(manifest["files"]) != expected or actual != expected | {player_folder.MANIFEST}:
        raise SystemExit(f"Unexpected synthetic player contents: {sorted(actual)}")
    for name, digest in manifest["files"].items():
        if player_folder.sha256(folder / name) != digest:
            raise SystemExit(f"Installed player checksum mismatch: {name}")
    print(f"[verify] player source {source}, checked {len(expected)} installed files")


def verify_portable_mac_app(work: Path) -> None:
    """Exercise the actual signed app/data pair on the macOS consumer runner."""
    config = port.LAYOUT.load_config("config.toml")
    build_dir = port.resolve(config["paths"]["build"])
    app = work / "portable app ü" / "Tank Battles Recomp.app"
    sources = player_folder.build_outputs(build_dir, False, app=True)
    content = player_folder.content_files(port.resolve(config["paths"]["vfs_root"]),
        port.resolve(config["paths"]["hdd0_root"]) / "home/00000001/exdata", "NPUB30154")
    runtime = json.loads((port.LAYOUT.runtime_bundle() / "manifest.json").read_text())
    identity = {"source_commit": port.LAYOUT.source_commit()}
    player_folder.assemble_app(app, sources, content, identity, runtime["build"]["minimum_macos"])
    data = player_folder.data_root(app)
    marker = data / "online/portable-check.txt"
    marker.write_text("preserve across rebuild and move")
    player_folder.assemble_app(app, sources, content, identity, runtime["build"]["minimum_macos"])
    moved = work / "relocated app ü"
    moved.mkdir()
    shutil.move(str(app), moved / app.name)
    shutil.move(str(data), moved / data.name)
    app, data = moved / app.name, moved / data.name
    if (data / "online/portable-check.txt").read_text() != "preserve across rebuild and move":
        raise SystemExit("Portable app rebuild or relocation lost user data")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    for name in ("TB_LOG_DIR", "TB_SETTINGS_FILE", "TB_LAUNCHER_UI_SMOKE", "TB_SESSION_CAPTURED"):
        env.pop(name, None)
    result = subprocess.run([str(player_folder.launcher_path(app)), "--offline"],
                            env=env, capture_output=True, text=True, timeout=120)
    logs = sorted((data / "logs").glob("session-*.log"))
    if not logs or "[milestone] first guest dispatch" not in logs[-1].read_text(errors="replace"):
        raise SystemExit(f"Relocated portable app did not start the player: {result.stdout}{result.stderr}")
    subprocess.run(["codesign", "--verify", "--deep", "--strict", str(app)], check=True)
    print("PASS: signed macOS app rebuilt, moved with portable data, launched and retained its signature")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--work", required=True, help="Writable directory for the workspace and player folder")
    parser.add_argument("--window-driver", choices=("dummy", "wayland", "x11"), default="dummy",
                        help="SDL backend for the launcher window smoke check")
    args = parser.parse_args()
    work = Path(args.work).resolve()
    port.LAYOUT = Layout(port.ROOT, work / "workspace")
    if not port.LAYOUT.packaged:
        raise SystemExit("Run this from an extracted builder (no package.json found)")
    port.LAYOUT.verify()
    print(f"[verify] builder files verified ({len(port.LAYOUT.package['files'])}); source {port.LAYOUT.source_commit()}")
    verify_toolchain(Toolchain(port.LAYOUT.toolchain()), work)
    elf = synthetic_title(work)
    run = Path(tempfile.mkdtemp(prefix="player-check-", dir=work))
    launcher = build(work, elf, run / "Tank Battles test folder")
    audit_player(launcher, port.LAYOUT.source_commit())
    launch(launcher, args.window_driver)
    if sys.platform == "darwin":
        verify_portable_mac_app(work)
    print("PASS: the downloaded builder built and started a synthetic player with only its own tools")
    return 0


if __name__ == "__main__":
    sys.exit(main())
