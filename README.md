# Tank Battles Recomp

Play **Tank Battles for PS3 (NPUB30154)** natively on Linux, Windows and Apple Silicon Macs. The standalone builder compiles your own copy locally. **The download contains no game files.**

## Build and play

Download your platform's builder from [GitHub Releases](https://github.com/leomoon/tank-battles-recomp/releases). The builders include the compiler and build tools. You’ll need a Vulkan-capable GPU and driver to play.

- On **Linux (x86-64)**, make `Builder.AppImage` executable in your file manager or with `chmod +x Builder.AppImage`, then open it. For systems without FUSE, see the [AppImage launch options](docs/TOOLCHAIN.md#the-standalone-builders).
- On **Windows (x64)**, open `Builder.exe`.
- On a **Mac with Apple silicon (M1 or newer)**, running **macOS 14 or newer**, unzip `Builder-macOS-arm64.zip` and open **Tank Battles Builder.app**. If prompted, click **Install Apple Build Tools** in the builder, approve Apple’s installation window, then click **Check Apple tools**. Compatible Command Line Tools or Xcode installations are detected automatically; no matching CI SDK version or Homebrew setup is needed. Intel Macs are not supported. Games run through MoltenVK on Metal; no separate Vulkan driver is needed. A release is notarized only when its notes say so; an unsigned build needs Control-click → Open the first time.

1. In the builder, select your purchased **NPUB30154 game package** (`.pkg`) and its **unlock file** (`.edat`).
2. Select your decrypted `EBOOT.elf`, or supply your scetool-format SELF keys under **Advanced** so the builder can decrypt it. Add your `.rap` under **Advanced** if your unlock uses license type 2. [Input details](docs/BUILD_FROM_SOURCE.md#what-you-need)
3. Choose **Install to**, click **Build**, then click **Play** when it finishes.

On a Mac the builder creates **Tank Battles Recomp.app** and a **Tank Battles Recomp.data** folder beside it (default `~/Games`). The `.data` folder contains your game files, saves, settings, account records and logs. Keep the app and its matching `.data` folder together when moving them; if you rename the app, rename the `.data` folder to match. Remembered passwords are stored in your login Keychain. The app is signed locally (ad hoc), which is different from a downloaded, notarized app.

To play again, open **Play Tank Battles** (`Play Tank Battles.exe` on Windows) in the folder you chose. Keep or move the whole folder together. It contains your game, saves, and settings, so keep it private. Rebuilding into the same folder preserves your saves and settings.

Open **Display settings** in the launcher to choose Windowed or Borderless fullscreen, which fills your desktop. Window size controls the window on your desktop. Internal resolution offers 50% (360p), 75% (540p), Native (720p, the default), 150% (1080p), 200% (1440p), and 300% (4K). Coordinate mapping, single-pass scene rendering and GPU resolve/presentation support every preset; broader integration and performance validation remain in progress. Higher resolutions use more GPU power. Save your changes before starting the game. If a setting is unavailable, the game uses Native and shows a notification. You can also select Native again in Display settings.

On a Mac, use **Cmd+F** for fullscreen and **Cmd+2 / Cmd+3 / Cmd+4** for Friends, the FPS counter and FXAA (Mac keyboards have no function keys by default; F2/F3/F4/F11 also work when your keyboard sends them). **Cmd+Q** quits.

During play, **F11** or **Alt+Enter** switches between Windowed and Borderless fullscreen and saves your choice. **F2** opens Friends, **F3** toggles the FPS counter, and **F4** toggles FXAA antialiasing.

Windows, Linux and macOS builders use SDL3 through SDL2-compat for native support for the 2026 Valve Steam Controller without Steam Input. Keep the supplied libraries with the player: `SDL2.dll` and `SDL3.dll` beside both Windows executables, `lib/` on Linux, or `Frameworks/` inside the macOS app. Older builders using SDL2 alone do not provide that controller driver. Linux also needs permission to access Valve HID devices; see [controller access](docs/TOOLCHAIN.md#native-valve-controller-support).

On Windows, the game automatically prefers XInput when an XInput controller is connected and uses SDL otherwise. XInput slots keep their player numbers. For an SDL-only or mixed-controller setup, launch with `TB_PAD_BACKEND=sdl`; `TB_PAD_BACKEND=xinput` forces XInput. The default is `auto`. These overrides apply to the game, not the login launcher.

## Online multiplayer and network ports

Online play supports Battle and **two-player Campaign co-op**, with one player per computer and matching updated builds. To host Campaign, choose **Campaign → One player**, highlight a mission in the normal level-select screen, then press **F2** or **Select + Triangle** to invite a friend. On a Mac, **Cmd+2** also opens that dialog. The invited player accepts through **Online Battle → Accept Invitation** and joins the host's Campaign selector. The host chooses the mission and starts both players. Solo Campaign and the original two-local-controller option remain available.

Either player can dismiss the briefing or debrief for both screens. A successful mission advances both peers to the next level. Opening the original pause menu pauses both; play resumes when both pause menus are closed. The host saves completed Campaign progress. The invited player's existing solo/local progress is preserved. If a partner leaves, the host can return to solo level select or the main menu; the guest returns to the main menu. See [Campaign controls and validation](docs/ONLINE_CAMPAIGN_COOP.md) for details and current testing limits.

Each player needs a separate RPCN account. Room discovery and invitations use RPCN, while gameplay connects directly between players over **UDP port 3658**. Being able to sign in or see a public room does not confirm that the direct gameplay connection is reachable.

- Allow the game executable through your operating system's firewall for the network you are using, including Public networks when appropriate.
- If players on different networks cannot connect, your router/NAT setup may require **port forwarding: external UDP 3658 → the gaming computer's local IP address, UDP 3658**. Reserve that local IP address in your router so the rule continues to point to the correct computer. This is **UDP**, not TCP.
- Players also need outbound access to the configured RPCN TCP endpoint (normally **31313**) and **UDP 3657** for endpoint discovery. These RPCN server ports do not need to be forwarded to the players' computers.
- Phone hotspots and carrier-grade NAT may prevent incoming connections and may not offer usable port forwarding. A Windows/Linux firewall rule cannot open the carrier's NAT. The native player currently has no automatic UPnP port mapping or gameplay relay fallback, so some mobile or restricted networks may be unable to connect directly.

Players on the same local network may connect successfully even when connections between different networks fail. Port forwarding may help a router/NAT restriction, but it does not guarantee connectivity on every network. See [RPCN rooms and peer transport](docs/RPCN_ROOMS.md) for details.

Tagged builders disable developer profiling and capture switches. Normal session logs, error reports, the FPS counter and display settings remain available. See [production and developer diagnostics](docs/RELEASE_DIAGNOSTICS.md) for diagnostic builds.

## Source build and credits

Built with ps3recomp, SDL2, and Vulkan. The developer setup, full credits, and third-party licenses are in the [source-build guide](docs/BUILD_FROM_SOURCE.md).
