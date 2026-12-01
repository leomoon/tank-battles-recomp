# Tank Battles Recomp

Play **Tank Battles for PS3 (NPUB30154)** natively on Linux, Windows and Apple Silicon Macs. The standalone builder compiles your own copy locally. **The download contains no game files.**

## Build and play

Download your platform's builder from [GitHub Releases](https://github.com/leomoon/tank-battles-recomp/releases). Both builders include the compiler and build tools. You’ll need a Vulkan-capable GPU and driver to play.

- On **Linux (x86-64)**, make `Builder.AppImage` executable in your file manager or with `chmod +x Builder.AppImage`, then open it. For systems without FUSE, see the [AppImage launch options](docs/TOOLCHAIN.md#the-standalone-builders).
- On **Windows (x64)**, open `Builder.exe`.
- On a **Mac with Apple silicon (M1 or newer)**, running **macOS 14 or newer**, unzip `Builder-macOS-arm64.zip` and open **Tank Battles Builder.app**. If prompted, click **Install Apple Build Tools** in the builder, approve Apple’s installation window, then click **Check Apple tools**. Compatible Command Line Tools or Xcode installations are detected automatically; no matching CI SDK version or Homebrew setup is needed. Intel Macs are not supported. Games run through MoltenVK on Metal; no separate Vulkan driver is needed. A release is notarized only when its notes say so; an unsigned build needs Control-click → Open the first time.

1. In the builder, select your purchased **NPUB30154 game package** (`.pkg`) and its **unlock file** (`.edat`).
2. Select your decrypted `EBOOT.elf`, or supply your scetool-format SELF keys under **Advanced** so the builder can decrypt it. Add your `.rap` under **Advanced** if your unlock uses license type 2. [Input details](docs/BUILD_FROM_SOURCE.md#what-you-need)
3. Choose **Install to**, click **Build**, then click **Play** when it finishes.

On a Mac the builder creates **Tank Battles Recomp.app** (default `~/Games`). Move or rename it freely. Your game files, saves, settings, accounts and logs are kept in `~/Library/Application Support/Tank Battles Recomp/Player` (logs also in `~/Library/Logs/Tank Battles Recomp` for direct runs), never inside the app; remembered passwords are stored in your login Keychain. The app is signed locally (ad hoc), which is different from a downloaded, notarized app. Keep the data folder private.

To play again, open **Play Tank Battles** (`Play Tank Battles.exe` on Windows) in the folder you chose. Keep or move the whole folder together. It contains your game, saves, and settings, so keep it private. Rebuilding into the same folder preserves your saves and settings.

Open **Display settings** in the launcher to choose Windowed or Borderless fullscreen, which fills your desktop. Window size controls the window on your desktop. Internal resolution offers 50% (360p), 75% (540p), Native (720p, the default), 150% (1080p), 200% (1440p), and 300% (4K). Coordinate mapping, single-pass scene rendering and GPU resolve/presentation support every preset; broader integration and performance validation remain in progress. Higher resolutions use more GPU power. Save your changes before starting the game. If a setting is unavailable, the game uses Native and shows a notification. You can also select Native again in Display settings.

On a Mac, use **Cmd+F** for fullscreen and **Cmd+2 / Cmd+3 / Cmd+4** for Friends, the FPS counter and FXAA (Mac keyboards have no function keys by default; F2/F3/F4/F11 also work when your keyboard sends them). **Cmd+Q** quits.

During play, **F11** or **Alt+Enter** switches between Windowed and Borderless fullscreen and saves your choice. **F2** opens Friends, **F3** toggles the FPS counter, and **F4** toggles FXAA antialiasing.

## Source build and credits

Built with ps3recomp, SDL2, and Vulkan. The developer setup, full credits, and third-party licenses are in the [source-build guide](docs/BUILD_FROM_SOURCE.md).
