# Build Tank Battles Recomp from source

For the standalone builders, see the [player guide](../README.md).

A native Linux and Windows port of **Tank Battles for PS3 (NPUB30154)** using static recompilation. The game's PPU/SPU code is translated locally into C/C++ and compiled with a PS3 runtime and Vulkan renderer. Battle and Campaign are playable.

**This repository does not contain the game, its assets, purchased licenses, private keys or generated game code. You must provide your own legitimately purchased copy.**

## What you need

Put your original game files here:

```text
game/
├── input/
│   ├── tank-battles_NPUB30154.pkg
│   └── tank-battles_NPUB30154_key.edat
└── keys                  # Your scetool-format SELF key file
```

The tested original unlock EDAT needs no RAP. If your purchased unlock uses license type 2, also provide its `.rap` in `game/input/`. Everything under `game/` is ignored by Git.

For executable decryption, supply a scetool-format key file supporting NPDRM revision `0001`, including `NP_klic_free` and `NP_klic_key`. Alternatively, pass an existing local RPCS3 source checkout with `--rpcs3-source /path/to/rpcs3`. No keys or game files are downloaded, and no manual RPCS3 extraction/decryption is needed.

## Linux

### Build dependencies

Requires Python 3.11+ and a C17/C++20 compiler.

**Arch Linux / Omarchy:**

```bash
sudo pacman -S --needed base-devel git python python-pip cmake ninja pkgconf sdl2-compat vulkan-headers vulkan-icd-loader glslang spirv-tools curl
```

**Ubuntu 24.04+ / Debian 13+:**

```bash
sudo apt update
sudo apt install build-essential git python3 python3-venv python3-pip cmake ninja-build pkg-config libsdl2-dev libvulkan-dev glslang-dev glslang-tools spirv-tools libcurl4-openssl-dev
```

Also install your GPU's Vulkan driver. Arch uses [sdl2-compat](https://archlinux.org/packages/extra/x86_64/sdl2-compat/) for SDL2; Ubuntu's [glslang packages](https://packages.ubuntu.com/noble/glslang-dev) include the development libraries required by the build.

### Build and run

```bash
git clone https://github.com/leomoon/tank-battles-recomp.git
cd tank-battles-recomp
python3 -m venv .venv
source .venv/bin/activate
python -m pip install -r external/ps3recomp/requirements.txt cmake ninja
```

Add your files as shown above, then:

```bash
python scripts/port.py setup --jobs 4
python scripts/port.py run
```

Setup extracts the package, decrypts the executable, prepares the unlock, translates the game and builds a stripped Release executable at `build-player/TankBattlesRecomp`. Asset caches are created at first launch, so that launch takes longer. Lower `--jobs` if compilation uses too much memory. The ps3recomp source is already included.

Use `setup --check` to report missing files before building. Setup resumes verified work after an interruption. A manually decrypted executable can be supplied with `--elf /path/to/EBOOT.elf`, or use your RPCS3 executable with `--rpcs3 /path/to/rpcs3`. Installed-dump and other options: [Setup reference](SETUP.md).

Controllers are supported. Keyboard: **Z = Cross, X = Circle, arrows = movement, Enter = Start**. **F3** toggles the FPS overlay, **F4** toggles optional FXAA antialiasing, and **F11 / Alt+Enter** toggles fullscreen. FXAA starts off and remembers your choice.

The overlay starts hidden. Display, overlay and FXAA preferences are saved in `game/settings.ini`. Session logs go to `~/.local/state/tank-battles-recomp/logs/` (or `$XDG_STATE_HOME`); `run --console` prints to the terminal. Developer profiles and diagnostic switches: [Runtime reference](RUNTIME.md).

### Production and developer diagnostics

Fresh source builds disable developer diagnostics by default, including optimized Release builds. Existing developer build caches can retain ON; configure with `-DTB_DEVELOPER_DIAGNOSTICS=OFF` before producing a release. Tagged builders carry production runtimes and build games with the matching production policy. Manual CI builds default to production; enable the **developer_diagnostics** input to produce a diagnostic builder. Environment variables cannot re-enable captures compiled out of a production runtime.

For an already prepared source checkout, select the policy when configuring:

```bash
python scripts/port.py configure -- -DTB_DEVELOPER_DIAGNOSTICS=ON
python scripts/port.py build --jobs 4
```

Use `OFF` for production behavior. A prebuilt runtime bundle determines its consumer's policy; changing a consumer option alone cannot convert that runtime. Rebuilding with a different builder updates the inherited cached policy automatically. Session log locations and player-facing FPS, FXAA and display settings remain available in both modes. See [the policy and measured results](RELEASE_DIAGNOSTICS.md).

### Display settings

The movable player's **Play Tank Battles** launcher includes Display settings both signed in and signed out. It shares `game/settings.ini` with the game. Windowed mode supports Remember last and 1280×720, 1920×1080, or 2560×1440 initial window sizes. A tiling compositor can choose the final window size. Borderless fullscreen uses the desktop dimensions and disables the window-size selector.

Internal resolution is independent of the window size. Native (100%) resolves to 1280×720, 150% to 1920×1080, 200% to 2560×1440, and 300% to 3840×2160. Higher settings increase GPU memory and rendering work. Changes apply on the next game launch. Save applies the draft, Cancel discards it, and Restore defaults selects Windowed, Remember last, and Native until you save.

The launcher also includes `50% (360p)` and `75% (540p)`. Their preferences save, reload and reach the runtime. Coordinate mapping and single-pass scene ownership support both lower presets; downscale resolve and gameplay performance validation remain pending. The labels describe the intended internal images, not the window size or a verified performance improvement.

For a direct source run, the same preferences use `fullscreen = 0` or `1`, `window_preset = 0`, `720`, `1080`, or `1440`, and `render_scale = 50`, `75`, `100`, `150`, `200`, or `300` in the settings file. `TB_RENDER_SCALE` and `PS3RECOMP_FULLSCREEN` override the file for a diagnostic launch. The game logs its loaded display preferences at startup. The capture and gameplay measurement tools accept all six percentages and pass the requested value explicitly. If resources or a render path cannot support a requested scale, it uses the Native path. Resource allocation failures also show a notification. To recover, choose Native in the launcher or set `render_scale = 100` in the settings file before relaunching.

The runtime bundle includes CPU checks for preferences, window behavior, render-scale geometry and single-pass FIFO submission, plus the `vulkan_render_scale`, `vulkan_draw_groups`, `vulkan_depth16`, and `vulkan_nv3089` fixtures for GPU hosts. The tag/manual builder workflow runs the CPU checks and builds the Vulkan fixtures. Its clean-machine consumer checks compile a synthetic player using the packaged tools, navigate the launcher settings, verify the saved settings reach that player, and run the single-pass submission check. GPU fixtures need a Vulkan device and run separately; `vulkan_render_scale --ownership-only` exercises ownership and recovery independently of the full rendering acceptance suite.

### Keep a finished build

For your own use outside this source checkout, copy `build-player/TankBattlesRecomp` and `game/dev_hdd0/` into a new folder, then create an empty `game/dev_hdd1/` directory:

```text
TankBattles/
├── TankBattlesRecomp
└── game/
    ├── dev_hdd0/          # Installed game, unlock and saves; copy the whole folder
    │   └── game/NPUB30154/USRDIR/EBOOT.elf
    └── dev_hdd1/          # Writable cache
```

From that folder, launch:

```bash
./TankBattlesRecomp game/dev_hdd0/game/NPUB30154/USRDIR/EBOOT.elf
```

The executable still needs the ELF and game data. Python, the SDK, generated C/C++ sources, original PKG and SELF key file are not needed to play. The destination Linux system needs compatible SDL2, glslang/SPIRV-Tools and libcurl runtime libraries, the Vulkan loader and a GPU driver; this is not a self-contained AppImage. Saves are under `game/dev_hdd0/home/00000001/savedata/`.

This finished folder contains game code, assets and your license material. Keep it private.

## macOS (Apple Silicon)

Native arm64 only (macOS 14 or newer; Intel Macs and universal binaries are not supported). Install Apple's Command Line Tools (`xcode-select --install`), then the development dependencies, whose verified versions are pinned in `ci/macos/dev-dependencies.json`:

```bash
brew install python@3.12 cmake ninja sdl2-compat molten-vk vulkan-loader vulkan-headers glslang spirv-tools spirv-cross
python3 scripts/macos_dev_deps.py check          # reports versions that differ from the verified ones
/opt/homebrew/bin/python3.12 -m venv .venv && source .venv/bin/activate
python -m pip install -r external/ps3recomp/requirements.txt
python scripts/port.py setup --jobs 8
python scripts/port.py run
```

Rendering uses the Vulkan backend through MoltenVK (the SDK's Metal backend is only a fallback: configure with `-DPS3RECOMP_RSX_VULKAN=OFF`). Homebrew libraries are built for your own macOS version, so a development build is not relocatable; the standalone builder builds its own copies against macOS 14. Set `TB_VULKAN_LIBRARY` to force a particular loader. Hotkeys on a Mac keyboard: **Cmd+F** fullscreen, **Cmd+2/3/4** = F2/F3/F4. Session logs go to `~/Library/Logs/Tank Battles Recomp/`, `run --console` prints to the terminal.

Limitations: no 60 FPS promise on every chip. Measured on an M4 Pro (macOS 27.2, 3024x1964 Retina): about 59 FPS at Native and 200% on the menu and loading screens of the purchased game (`TB_GAMEPLAY_TIMING`, 40 s each); in-battle online sessions against Linux/Windows hosts were not measured. The known Metal difference is that non-finite depth bit patterns are not preserved through buffer-to-depth copies (they never occur in rendering). MoltenVK's portability subset lacks point polygons and sampler mip-LOD bias; the renderer uses neither. Test with `cmake -DTB_BUILD_RUNTIME_BUNDLE=ON -DTB_TEST_VULKAN=ON -DTB_TEST_VULKAN_WINDOW=ON` for the GPU and window fixtures (these need a desktop session).

## Windows

Windows 10 or 11 (x64) with a Vulkan GPU driver. Tested on an Intel Iris Pro 580 NUC, which reaches about 30 FPS; it is CPU-limited, see [performance notes](OPTIMIZATION.md). Install the newest GPU driver available for your hardware.

### Build dependencies

- [Visual Studio Build Tools 2026](https://visualstudio.microsoft.com/downloads/) with **Desktop development with C++** and **C++ Clang Compiler for Windows** (clang-cl). CMake comes with it.
- [Python](https://www.python.org/downloads/) 3.11 or newer, and Git.

Run every command below in **Developer PowerShell for VS 2026**. If `clang-cl --version` is not found there, add the bundled LLVM tools for the session:

```powershell
$env:PATH = "$env:VCINSTALLDIR\Tools\Llvm\x64\bin;$env:PATH"
```

Then:

```powershell
git clone https://github.com/leomoon/tank-battles-recomp.git
cd tank-battles-recomp
python -m venv .venv
.venv\Scripts\Activate.ps1
python -m pip install -r external/ps3recomp/requirements.txt
```

### Runtime bundle

The player links a prebuilt, game-free *runtime bundle*: the PS3 runtime, Vulkan renderer and host services. It must come from the same commit as your checkout. Either:

- **Download it** from the repository's **Game-free Windows Vulkan runtime** GitHub Actions run for your commit, and extract it to a folder such as `build-runtime\runtime-bundle`. Your clang-cl version must then match the one that built it (currently Clang 22.1.3); setup refuses a mismatch.
- **Or build it** with the same pinned [vcpkg](https://github.com/microsoft/vcpkg) dependencies as CI:

  ```powershell
  git clone https://github.com/microsoft/vcpkg C:\vcpkg
  git -C C:\vcpkg checkout 0df93a05b9de080129e653ec4776d7e14a1b2e4f
  C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
  cmake -S . -B build-runtime -A x64 -T ClangCL -DTB_BUILD_RUNTIME_BUNDLE=ON -DPS3RECOMP_RSX_VULKAN=ON `
    -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake `
    -DVCPKG_MANIFEST_DIR=ci/windows-runtime -DVCPKG_TARGET_TRIPLET=x64-windows-static
  cmake --build build-runtime --config Release --parallel 4
  cmake --build build-runtime --config Release --target runtime_bundle
  ```

  The bundle is written to `build-runtime\runtime-bundle`. Delete that folder before packing again.

Details: [Runtime bundle reference](RUNTIME_BUNDLE.md).

### Build and run

Add your files as shown in [What you need](#what-you-need), then:

```powershell
python scripts/port.py setup --runtime-bundle build-runtime\runtime-bundle --jobs 4
python scripts/port.py run
```

Setup extracts the package, decrypts the executable, prepares the unlock, translates the game and compiles it locally against the bundle. The result is `build-player\Release\TankBattlesRecomp.exe`. The full compile takes about 10 minutes on a 4-core CPU; lower `--jobs` if it uses too much memory. The first launch creates asset caches and takes longer. `setup --check` reports missing files without building.

Controls and saved preferences are the same as on Linux. Session logs go to `%LOCALAPPDATA%\tank-battles-recomp\logs\`; `run --console` prints to the terminal. Saves are under `game\dev_hdd0\home\00000001\savedata\`.

To play without Python, put this in a `.bat` file in the repository folder:

```bat
@echo off
cd /d "%~dp0"
build-player\Release\TankBattlesRecomp.exe "game\dev_hdd0\game\NPUB30154\USRDIR\EBOOT.elf"
```

The build folder and `game\` contain game code, assets and your license material. Keep them private.

### Optional: a faster, profile-guided build

Profile-guided optimization lowers the main thread's CPU time by about 10% on the tested NUC. It compiles an instrumented player, records one Battle round with it and recompiles. The profile comes from your game, so it stays local:

```powershell
python scripts/port.py configure --build-dir build-pgo-gen --runtime-bundle build-runtime\runtime-bundle -- -DTB_TITLE_PGO=generate
cmake --build build-pgo-gen --config Release --target TankBattlesRecomp
New-Item -ItemType Directory -Force analysis\pgo | Out-Null
$env:LLVM_PROFILE_FILE = "$PWD\analysis\pgo\battle-%p.profraw"
python scripts/port.py run --build-dir build-pgo-gen   # play a Battle round for a minute, then close the window
Remove-Item Env:LLVM_PROFILE_FILE
llvm-profdata merge -o analysis\pgo\battle.profdata analysis\pgo\battle-*.profraw
python scripts/port.py configure --build-dir build-player --runtime-bundle build-runtime\runtime-bundle -- "-DTB_TITLE_PGO=$PWD\analysis\pgo\battle.profdata"
cmake --build build-player --config Release --target TankBattlesRecomp
```

The instrumented build runs noticeably slower; only the final build is for playing. Repeat the profile after the translated game sources change.

## Built with

- [ps3recomp](https://github.com/sp00nznet/ps3recomp) by Ned Heller / sp00nznet: static recompiler and PS3 runtime. Vendored source and license details: [external/README.md](../external/README.md).
- [God of War: Ascension Recomp](https://github.com/bc160201983/GoW-Ascension-Recomp): adapted texture-decoding work and implementation references. [MIT notices](../licenses/GoW-Ascension-Recomp-MIT.txt).
- [Twisted Metal's SELF decryptor](https://github.com/sp00nznet/twistedmetal), through the God of War port: our portable executable-decryption tool. [MIT license](../licenses/twistedmetal-MIT.txt).
- [RPCS3](https://github.com/RPCS3/rpcs3): reference behavior and public RAP format data. [GPL-2.0 notice](../licenses/RPCS3-GPL-2.0.txt).
- [SDL2](https://www.libsdl.org/), [Vulkan](https://www.vulkan.org/) and [glslang](https://github.com/KhronosGroup/glslang): input, audio, windowing and graphics.

Unofficial project, not affiliated with Gameloft or Sony. Third-party components retain their own licenses.
