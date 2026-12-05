# Redistributable build toolchain for the standalone builders

The standalone builders compile each player's private executable on the player's own machine, from their purchased inputs, without installed development tools. That needs a compiler, linker, C/C++ runtime and build tools that may legally ship inside `Builder.exe` and `Builder.AppImage`. The Microsoft Build Tools and Windows SDK used by the ClangCL route may not be redistributed, so the builders use a different, freely redistributable stack. The ClangCL/vcpkg route in [RUNTIME_BUNDLE.md](RUNTIME_BUNDLE.md) remains the developer and CI path for MSVC-ABI Windows builds.

## The stack

| Component | Pinned | Role | Licence |
| --- | --- | --- | --- |
| Zig 0.15.2 | linux and windows host archives | The only compiler and linker: clang/lld, libc++, glibc 2.31 stubs, mingw-w64 | MIT; bundled LLVM Apache-2.0 with LLVM exception; mingw-w64 ZPL/public domain; glibc headers LGPL |
| CMake 4.5.1 | official binaries | Build configuration | BSD-3-Clause |
| Ninja 1.13.2 | official binaries | Build execution | Apache-2.0 |
| CPython 3.13.18 (python-build-standalone 20261110) | install_only_stripped | Runs setup, the PPU/SPU lifter and title patches | PSF-2.0 plus bundled notices |
| capstone, pycryptodome, construct, tabulate, tqdm, colorama | wheels per host | Lifter dependencies from `external/ps3recomp/requirements.txt` | BSD-3, BSD/Public Domain, MIT, MIT, MPL-2.0/MIT, BSD-3 |

Every URL and SHA-256 is in [`ci/toolchain/manifest.json`](../ci/toolchain/manifest.json). Most digests are the publisher's own (Zig's index, GitHub release asset digests, PyPI). The Khronos tag archives and libiconv publish no digest; theirs were recorded when pinned and are marked so in the manifest.

Targets: x86_64 Linux with a glibc 2.31 baseline (Ubuntu 20.04, Debian 11, Fedora 32 and newer), and x86_64 Windows 10 or newer with the mingw-w64 GNU ABI and the Universal CRT. Windows players use the bundled SDL2-compat and SDL3 DLLs plus Windows system DLLs (Universal CRT, kernel/user/GDI, Winsock, D3D12, DXGI, D3DCompiler_47). No libc++ or mingw runtime DLL is shipped or needed. Linux players link `libc`, `libm`, `libpthread` and `libdl`, and load Wayland, X11, xkbcommon, PulseAudio, ALSA, udev and the Vulkan driver at run time.

## Diagnosing builder startup

Pressing Build creates `logs/bootstrap-<id>.log` in the selected workspace before starting a child process. The window reports that path. The log records the interpreter, exact engine command, Python version preflight, process ID or spawn exception, and exit status. Each launch attempt has a separate adjacent `.attempt-N.log` containing the engine's original output, including import failures before the normal setup log exists.

Startup runs outside the window's UI thread. If no engine output arrives within 15 seconds, the window stops that child and retries startup once. Windows recovery uses a new hidden console instead of `CREATE_NO_WINDOW`. After any engine output, the builder never automatically replays the build; later configure/build silence is governed by the engine's own progress reporting. Failures show the bootstrap log and exit status rather than leaving an idle window.

The engine receives `stdin=DEVNULL`. Cancellation uses a separate builder-owned control file with a heartbeat, so closing or losing the parent still stops the engine's owned build processes. The command-line `--stdin-control` interface remains available for existing automation.

## Native Valve controller support

Release dependencies on Windows, Linux and macOS build the same pinned SDL3 and SDL2-compat sources. SDL3 supplies the 2026 Valve Steam Controller HID driver; SDL2-compat preserves the APIs used by the launcher and game. Steam Input is not required. Windows-only compiler patches stay restricted to the Windows build.

Linux players carry `lib/libSDL2-2.0.so.0` and `lib/libSDL3.so.0`. Both executables find them through paths relative to themselves, and the adapter finds SDL3 beside its own library. Runtime bundles also carry the libraries for game-free fixtures and relocated consumers. macOS carries SDL2 and SDL3 dylibs in the app's Frameworks directory; the bundle retains the exact `libSDL3.dylib` name used by the adapter's loader. No system SDL installation is required by these players.

Linux desktop users need read/write access to the Valve controller's HID devices. Install your distribution's Valve/Steam controller udev rules if they are absent; the Steam client itself does not have to run. [Valve's device rules](https://github.com/ValveSoftware/steam-devices/blob/master/60-steam-input.rules) grant access for Valve USB and Bluetooth HID devices. Reconnect the controller after installing or reloading rules, and run the game as your normal desktop user. The builder does not change system device permissions.

## macOS (Apple Silicon)

`python3 scripts/toolchain.py fetch|stage --host macos` stages pinned CMake, Ninja, CPython (aarch64) and macOS wheels. **Zig is not used on macOS.** The compiler and SDK come from Apple's Command Line Tools or the selected Xcode installation. The builder offers **Install Apple Build Tools** to open Apple’s installer and **Check Apple tools** to detect installation or updates. `stage` records compiler and SDK information for provenance, but `cmake/clang-macos.cmake` discovers local tools using `/usr/bin/xcrun` at configure time. The consumer requires Apple clang 15 or newer and a suitable SDK for deployment target 14.0; it does not require the CI compiler or SDK revision. No Homebrew setup is required.

Before game translation, setup links and runs the original synthetic PPU/SPU consumer against the bundled runtime using the local Apple tools. Successful results are cached by the runtime manifest, staged toolchain and local compiler/SDK identity; changing any of these repeats the check. Failures retain `workspace/compatibility/apple-tools-*/compatibility.log`. The ordinary runtime ABI, ARM64 architecture, deployment-target and file-integrity checks remain enforced, and Linux/Windows retain their exact toolchain/compiler checks. The generated game uses bundled runtime libraries and does not require Apple’s build tools to play.

`python3 scripts/build_runtime_deps.py --target macos` builds SDL2, glslang, SPIRV-Tools and SPIRV-Cross with that toolchain and thins the pinned upstream MoltenVK 1.4.2 release to arm64. libcurl and libiconv are the system's. `scripts/macos_bundle.py verify` checks every Mach-O: arm64 only, no absolute runpaths, dependencies only bundled or under /usr/lib and /System, and a minimum macOS no higher than declared (14.0). Redistribution terms (Apache-2.0 MoltenVK and SPIRV-Cross, Zlib SDL2, BSD/Apache/MIT glslang) are listed in `ci/toolchain/manifest.json` and `NOTICES-macos.txt`.

`package_builder.py macapp` makes `Tank Battles Builder.app`: a Mach-O launcher, the staged Python/CMake/Ninja, scripts and the verified runtime bundle. Without credentials it is signed ad hoc and is labelled unsigned (Gatekeeper asks the user to approve it); with a Developer ID identity every nested Mach-O is signed with the hardened runtime, the runtime manifest is resealed, and the workflow notarizes and staples it. A locally built player is only ad-hoc signed. `audit_builder.py` accepts the `.app`.

Players are built as `Tank Battles Recomp.app` (`--output ….app`), paired with `Tank Battles Recomp.data` in the same directory. Executables and libraries stay inside the signed app; game files, saves, settings, account records and logs live in its sibling `.data` folder. Moving both together preserves the player. Renaming the app requires renaming its `.data` folder to match. Each app name has its own data directory, and rebuilds update installed game content while preserving mutable user files. Remembered passwords remain in macOS Keychain.

Older files under `~/Library/Application Support/Tank Battles Recomp/Player` are left intact. After building a new portable player, existing saves, settings and account records can be copied into the corresponding paths of its `.data` folder. The builder workspace and builder preferences remain in Application Support; they are separate from the generated player's portable data.

## Runtime dependencies built with the same compiler

`scripts/build_runtime_deps.py` builds these from the pinned sources as static libraries, with the same Zig, for each target. The runtime bundle carries the resulting libraries, headers and relocatable CMake packages, so players link against nothing from the machine.

| Library | Version | Licence | Notes |
| --- | --- | --- | --- |
| SDL2 | 2.32.10 | Zlib | Linux: native Wayland and X11 (XInput2, XRandR), PulseAudio, ALSA and udev, loaded at run time. |
| Vulkan-Headers, SPIRV-Headers, SPIRV-Tools, glslang | vulkan-sdk-1.4.363.0 | Apache-2.0, MIT, BSD-3 | glslang with HLSL legalization through SPIRV-Tools-opt. SPIRV-Tools' shared library is removed after install. |
| OpenSSL | 3.6.5 | Apache-2.0 | Linux trust store at `/etc/ssl` |
| curl | 8.23.0 | curl (MIT-style) | OpenSSL backend; TLS sockets only |
| GNU libiconv | 1.18 | LGPL-2.1-or-later | Windows only |

Building the dependencies needs Perl and make on the Linux CI machine for OpenSSL and libiconv. SDL2 needs pkg-config, wayland-scanner, and the Wayland, EGL, xkbcommon, X11, PulseAudio, ALSA and udev development headers. These are build-machine requirements only; nothing from them ships.

The Linux launcher and game prefer native Wayland when `WAYLAND_DISPLAY` is set and fall back to X11 when Wayland is unavailable. Set `SDL_VIDEODRIVER=wayland` or `SDL_VIDEODRIVER=x11` to select either backend explicitly. Both windows request high-DPI support.

## Redistribution obligations

- Ship each component's licence text and notices with the builder (the toolchain's own `LICENSE` files, CPython's notices, and the `licences/` directory of the runtime bundle).
- **libiconv is LGPL and is linked statically into Windows players.** The builder must ship the exact libiconv 1.18 source archive (its SHA-256 is in the manifest) with its licence. Players are built locally from objects and the static library, so users can always relink against a modified libiconv, which satisfies the LGPL's relinking requirement.
- Zig's glibc headers and stubs are LGPL; using them to compile does not place the player under the LGPL. The Linux player links the system glibc dynamically.
- No purchased content, keys, generated PPU/SPU code, saves or RPCN credentials are part of any toolchain or bundle payload.

## Size

Unpacked: the Linux host toolchain is about 750 MB (Zig 330 MB, CMake 150 MB, Python 160 MB, wheels and Ninja the rest). The Linux runtime bundle is about 216 MB, mostly SPIRV-Tools, glslang and OpenSSL static libraries plus the game-free test tools. Both compress roughly four to one. A full player build additionally needs several gigabytes of workspace for the generated translation units and object files.

## Reproduce

```sh
python scripts/toolchain.py fetch --host linux --cache ~/.cache/tb-toolchain --sources
python scripts/toolchain.py stage --host linux --cache ~/.cache/tb-toolchain --dest /opt/tb-toolchain
python scripts/build_runtime_deps.py --toolchain /opt/tb-toolchain --cache ~/.cache/tb-toolchain --target linux --prefix /opt/tb-deps/linux
cmake -S . -B build-zig/linux -G Ninja -DCMAKE_MAKE_PROGRAM=/opt/tb-toolchain/ninja \
  -DCMAKE_TOOLCHAIN_FILE=/opt/tb-toolchain/cmake/zig-linux.cmake \
  -DCMAKE_PREFIX_PATH=/opt/tb-deps/linux -DCMAKE_FIND_ROOT_PATH=/opt/tb-deps/linux \
  -DCMAKE_BUILD_TYPE=Release -DTB_BUILD_RUNTIME_BUNDLE=ON -DPS3RECOMP_RSX_VULKAN=ON \
  -DPython3_EXECUTABLE=/opt/tb-toolchain/python/bin/python3
cmake --build build-zig/linux && ctest --test-dir build-zig/linux
cmake --build build-zig/linux --target runtime_bundle
python scripts/verify_runtime_consumer.py --bundle build-zig/linux/runtime-bundle --output consumer-check \
  --source "$(git rev-parse HEAD)" --toolchain /opt/tb-toolchain
```

A real player links the same way from a relocated bundle and the user's local translations:

```sh
cmake -S cmake/player-consumer -B build-zig/player-linux -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_MAKE_PROGRAM=/opt/tb-toolchain/ninja -DCMAKE_TOOLCHAIN_FILE=/opt/tb-toolchain/cmake/zig-linux.cmake \
  -DPython3_EXECUTABLE=/opt/tb-toolchain/python/bin/python3 -DTB_RUNTIME_ROOT=/path/to/runtime-bundle \
  -DTB_RUNTIME_EXPECTED_SOURCE="$(git rev-parse HEAD)" -DRECOMP_DIR="$PWD/recompiled" -DTB_PORT_ROOT="$PWD"
cmake --build build-zig/player-linux
```

On the Linux reference host the Zig-built player reached audio initialization in each of 5 boots, as did the GCC player, and measured 50.6 FPS against GCC's 50.6 FPS in the same profiled 20-second Battle run.

Use `--target windows` and `zig-windows.cmake` for the Windows bundle; both are cross-built on Linux. `verify_runtime_consumer.py --toolchain` builds the synthetic title with only the staged CMake, Ninja, Python and Zig, with `PATH` limited to them and pkg-config disabled, and runs it when the bundle's target matches the host (otherwise it confirms the cross-link).

## Installed builder resources and the workspace

`scripts/package_resources.py assemble` lays out what a builder installs: the setup scripts that `port.py` needs (followed from its imports), the lifter and SDK headers from `external/ps3recomp`, the player CMake project, `config.toml`, the verified runtime bundle in `runtime/` and the staged toolchain in `toolchain/`. `package.json` records the source commit, runtime ABI and toolchain identity, plus the SHA-256 of every resource file. The audit refuses purchased formats, keys, saves, generated title code and object files.

When `package.json` is present, `port.py` runs in installed mode:

- The resources are read-only and every file setup writes goes to the workspace (`--workspace`, `TB_WORKSPACE`, or a per-user default: `~/.local/share/tank-battles-recomp/workspace`, `%LOCALAPPDATA%\TankBattlesRecomp\workspace`). Relative `config.toml` paths resolve in the workspace; `paths.sdk` resolves in the resources.
- The source identity comes from `package.json`, not Git, and modified resources are rejected before any work starts.
- `configure` and `build` use the packaged runtime and toolchain on both OSes, with `PATH` limited to the staged tools and Zig's cache inside the workspace.

A checkout keeps the existing behaviour and can select the same route with `--runtime-bundle DIR --toolchain DIR`, now on Linux as well as Windows. Translation signatures no longer include absolute paths, so moving the resources or workspace reuses translations; a build directory configured from moved resources is reconfigured automatically. `scripts/test_packaged_route.py` checks a read-only, relocated package with a workspace path containing spaces and non-ASCII characters, no Git, no network and only staged tools: first build, no-op reuse, interrupted-link resume, relocation, tampering and source-mismatch rejection.

## Setup engine

`scripts/setup_engine.py` is the single implementation behind `port.py setup` and the builder interface. It runs the existing pipeline as stages: `inputs` (purchased files, builder files, workspace space, job limits), `import`, `translate`, `configure` and `compile`. With `--json` it writes one event per line (`stage`, `progress` from the lifter and Ninja, `log`, and a final `result` with the player path or an error plus the action to take). Every run also writes `logs/setup-*.log` in the workspace.

- Damaged builder files and too little disk space are reported in `inputs`, before an hour of work. The space estimate credits existing translations, builds and caches.
- Parallelism is bounded by available memory: about 0.7 GB per compile job and 1.5 GB per translation worker, with 1.5 GB kept free. The reference title's largest translation unit peaks near 0.3 GB in Zig/clang, and two lifter workers near 1.9 GB in total. `--jobs` can only lower the result.
- Cancelling (SIGINT/SIGTERM, CTRL_BREAK on Windows, or `cancel` or end of input with `--stdin-control`) stops the engine's own child process trees and nothing else. Completed stages are kept, so the next run resumes; a failed or cancelled stage never records completion.
- Failures become one sentence and an action: a full drive, out of memory, failed translation, configuration or compilation (details in the log), or the input problem found by the checks.

`scripts/test_setup_engine.py` covers job bounds, error classification and cancellation of a child and its grandchild without touching an unrelated process. With a bundle and toolchain it also runs the packaged pipeline on synthetic input without network: injected translation failure, cancel during configure, resume, and a no-op repeat.

## The movable player folder

With `--output DIR` (always, for an installed builder; default `~/Games/Tank Battles Recomp`), setup's final `assemble` stage creates or updates a self-contained folder:

| Path | Contents | Replaced by a rebuild |
| --- | --- | --- |
| `Play Tank Battles[.exe]` | Native launcher (`launcher/`), built with the player | yes |
| `player/TankBattlesRecomp[.exe]`, `player/manifest.json` | Your private executable and the list of files this folder's builds own, with SHA-256 | yes |
| `game/dev_hdd0/game/NPUB30154/`, `game/dev_hdd0/home/00000001/exdata/` | Imported content and your unlock | listed files only |
| `game/dev_hdd0/home/00000001/savedata/`, `game/settings.ini` | Saves and preferences (including F4 FXAA) | never |
| `online/`, `logs/` | Optional RPCN profiles (`online/active` names the selected one) and session logs | never |

The launcher sets the same paths `port.py run` does, relative to its own location, then starts the player offline unless `online/active` selects a profile (`--offline` overrides). The folder needs no Python, checkout, workspace or compiler and can be moved or copied. Translations, objects and toolchain caches stay in the workspace. Updates copy only changed files and stage everything before the first replacement. A non-empty folder that is not a player folder is refused before any work starts. `--migrate-saves-from OLD_GAME_DIR` copies saves and settings into a new folder without overwriting anything there.

## Online accounts in the launcher

`Play Tank Battles` opens a small window (SDL2 from the runtime bundle, built-in font) with **Play online as NAME** when signed in, **Play offline**, **Sign in** and **Create account**. Online play is optional and nothing is preset: the game starts offline until you enter an RPCN server and an account. Accounts belong to the server entered and are separate from PlayStation Network. Each saved account is `online/<name>@<host>_<port>.account`, so the same name on two servers is two accounts; `online/active` selects one. **Sign out** keeps it; **Forget** removes it and its remembered password.

- The launcher checks credentials by running the player's `--rpcn-check` / `--rpcn-create-account` and reading its one-word `[rpcn-result]`: `signed_in`, `created`, `wrong_password`, `unknown_user`, `name_taken`, `email_taken`, `token_required`, `already_signed_in`, `unreachable`, `certificate`, `protocol`, `invalid_profile`. Each word maps to a sentence and a retry or back action. When a server needs an email verification token, the sign-in screen asks for it.
- Passwords never appear on a command line or in a log. Each check and each online launch writes a temporary runtime profile readable only by you in the OS temporary area (preferably `$XDG_RUNTIME_DIR` on Linux, with mode 0600) and erases it afterwards; leftovers from a crash are erased at the next start. **Remember me** stores the password in Windows Credential Manager or the Linux Secret Service, indexed by both server and username. If secure storage is unavailable, sign-in still works for this launcher session and the password must be entered again next time. Saved account files contain no password. Before online play, the launcher checks a remembered password with the server; if another computer changed it, the launcher removes the rejected credential and asks for the current password. A successful password reset removes only that server/user credential; requesting a code or submitting an invalid code leaves it intact. Without **Remember me** the password lasts only until the launcher closes.
- Servers with a publicly trusted certificate use the system's trust store: Windows' native store, or the distribution's CA bundle on Linux, found in the usual Debian/Fedora/openSUSE/Arch locations. Hostnames are always verified. **Advanced** accepts a private server's certificate (path, paste or drag-and-drop); it is copied into `online/` so the folder stays movable. The server's private key is never requested.
- The same functions are scriptable, with the password read from standard input: `"Play Tank Battles" --account sign-in|create|request-reset|reset-password|status|sign-out|forget --server HOST:PORT --user NAME [--email E] [--code CODE] [--token T] [--ca FILE] [--remember]`. `--play` checks a remembered password before starting online; it starts offline if none is remembered and reports an error if a remembered password is rejected or the server is unavailable. `--offline` always starts offline.

`online/` is never part of the player manifest, so rebuilding preserves accounts, and the builder never copies them.

## The standalone builders

Tag-push builds select `TB_DEVELOPER_DIAGNOSTICS=OFF` for every platform. The runtime manifest records the policy, locally compiled games inherit it, and release audits reject a diagnostic runtime. Manual workflow runs default to production and offer a `developer_diagnostics` checkbox for diagnostic artifacts. [Policy details and verification](RELEASE_DIAGNOSTICS.md).

`scripts/builder_app.py` opens the shared GTK4 builder window. On Linux it uses the desktop GTK4 library on Wayland or X11, with a Tk fallback where GTK4 is unavailable. Windows loads GTK4 from inside `Builder.exe`. Choose the game package, the unlock EDAT and the decrypted `EBOOT.elf` (or, under Advanced, SELF keys or a RAP), and where to install. **Build** runs the setup engine and shows progress and the log. **Cancel** stops the builder's processes and preserves completed stages. **Play** opens the finished player, and rebuilding keeps its saves and settings. Choices are remembered in `~/.config/tank-battles-recomp/builder.json` (`%APPDATA%\TankBattlesRecomp\builder.json`).

`scripts/package_builder.py` turns the resources into the two downloads:

| | `Builder.AppImage` | `Builder.exe` |
| --- | --- | --- |
| Contents | Resources for Linux (Linux-host toolchain, Linux runtime bundle), `NOTICES.txt` | Resources for Windows (Windows-host toolchain, Windows runtime bundle), pinned GTK4 libraries and resources, `NOTICES.txt`, and third-party sources |
| Start | AppImage type2 runtime 20251108 (pinned in the toolchain manifest) mounts a zstd squashfs and runs `AppRun`, which starts the staged Python with the builder window | A Zig-built stub verifies the appended zip's SHA-256, unpacks it once with Windows' `tar.exe` into `%LOCALAPPDATA%\TankBattlesRecomp\builder\<digest>` and starts `pythonw.exe` with the builder window |
| Without the default route | `./Builder.AppImage --appimage-extract`, then `squashfs-root/AppRun` (systems without FUSE) | `Builder.exe --extract FOLDER`, then `FOLDER\toolchain\python\pythonw.exe FOLDER\scripts\builder_app.py` |
| Size | about 196 MiB | about 280 MiB |

```sh
python scripts/package_builder.py resources --target linux --runtime-bundle build-zig/linux/runtime-bundle \
  --toolchain /opt/tb-toolchain --cache ~/.cache/tb-toolchain --output out/linux-resources
python scripts/package_builder.py appdir --resources out/linux-resources --output out/AppDir
python scripts/package_builder.py appimage --appdir out/AppDir --runtime ~/.cache/tb-toolchain/<digest> --output Builder.AppImage
python scripts/package_builder.py resources --target windows ... --toolchain /opt/tb-toolchain-windows --output out/windows-resources
python scripts/package_builder.py stub --toolchain /opt/tb-toolchain --output out/BuilderStub.exe
python scripts/package_builder.py exe --resources out/windows-resources --stub out/BuilderStub.exe --output Builder.exe
```

Both are made on Linux. The Windows toolchain is staged there with `toolchain.py stage --host windows`. Packaging its GTK4 resources also uses `zstd` and `glib-compile-schemas` (from `libglib2.0-bin` on Ubuntu). The MSYS2 UCRT64 package pins and source references are in `ci/toolchain/windows-gtk4.json`. Users get the runtime, schemas, and notices in the Windows download.

## Continuous integration and releases

Zig 0.15.2 is pinned for both hosts and both targets. Zig 0.17.1 stalled while preparing the MinGW runtime on a Windows desktop; a standalone C link passed with 0.15.2. Changing this pin rebuilds the runtime dependencies, runtime bundles and builder toolchains together, retaining the compiler and ABI checks between them.

Both payload formats normalize resource timestamps to 2000-01-01. Otherwise a packaging machine ahead of the consumer's clock can make CMake modules newer than generated Ninja files and cause a permanent regeneration loop.

`.github/workflows/standalone-builders.yml` (manual dispatch or any tag) builds both builders from one revision and caches downloads by the hashes of the toolchain and Windows GTK4 manifests.

1. **build** (Ubuntu) stages the Linux- and Windows-host toolchains and builds the dependencies and both runtimes with Zig. It runs the Linux runtime's tests, links relocated synthetic consumers with only the staged tools, and runs the game-free contract suites. It then packages `Builder.AppImage` and `Builder.exe` and audits both complete payloads with `scripts/audit_builder.py`. Finally it writes `SHA256SUMS`, `provenance.json` (source, toolchain manifest digest, toolchain identity, runtime build and ABI per artifact) and the notices.
2. **linux-consumer** and **windows-consumer** start from a clean runner that downloads only the artifact. Windows checks the same `Builder.exe` on Server 2022 and Server 2025; these are validation jobs, not additional release binaries. Each checks the checksum and relocates the builder into a path with spaces and a non-ASCII character. Linux strips the runner's compilers and tools; on Windows they are not on `PATH`. With the network blocked (a network namespace on Linux, firewall rules for every builder executable on Windows), each opens the builder window and runs `scripts/verify_builder.py` from inside the download. Linux checks both the builder and the generated launcher through X11 and native Wayland. That script first configures, links and runs C and C++ probes using a fresh compiler cache, with a four-minute deadline and retained compiler log. It then translates, compiles and assembles a synthetic player with the packaged engine, and starts it through the launcher. Both jobs also confirm that a modified or damaged download is refused.
3. **stage-release** combines the checked artifacts after both consumers pass. A tag push publishes a GitHub release named after the tag, with both builders, checksums, provenance and notices. Its notes list each commit's subject, linked short hash and author since the previous stable tag. The first release includes all commits through its tagged revision. Manual builds provide the combined Actions artifact.

`scripts/audit_builder.py` inspects every file of an extracted builder or of `Builder.exe`'s payload, not only those `package.json` lists. It refuses:

- PlayStation packages, executables and licences; keys, saves, RPCN accounts and private keys;
- generated title code, recognised by thousands of distinct lifted-function symbols, including object names inside static archives;
- executables and objects outside the verified runtime, toolchain, and Windows GTK4 library directory.

It also rejects modified resources, a mismatched source commit and tampered or unsafe `Builder.exe` payloads.
