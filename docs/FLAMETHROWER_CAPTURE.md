# Portable flamethrower capture protocol

Use Python 3.11 or later on Linux or macOS, on the diagnostic branch. Build with Ninja and `TB_DEVELOPER_DIAGNOSTICS=ON` for runtime and title. The runner checks the generated build metadata before launching; a runtime grant record is the subsequent gameplay smoke check. Use a newly built source player from the pinned diagnostic commit on each machine. Different-platform executable hashes will differ.

The runner preserves normal keyboard and physical controller input, uses an isolated locked profile and purchased title, and launches without RPCN. SDL selects its platform driver. It needs no X11 tools, Hyprland, `/proc`, injected libraries or Linux gamepad filters. On Linux, ungroup the one test window before playing. On macOS, operate the game normally with its native window.

```sh
python3 scripts/flamethrower_capture.py launch \
  --build analysis/rendering/flamethrower/build-linux \
  --output analysis/rendering/flamethrower/reference-01 \
  --profile analysis/rendering/flamethrower/profile \
  --content game/dev_hdd0/game/NPUB30154 \
  --source-hdd game/dev_hdd0 --trace --timeout 600
```

For macOS replace the build path with your diagnostic build directory. Supply the paths to your own purchased title and HDD. Add `--resume` only when reopening an existing isolated profile. Keep the launch terminal running and use another terminal for capture requests. Omit `--trace` for a separate visual baseline video recorded with the platform's screen recording tool. The runner limits sessions to 30 minutes and 16 requests. A one-second watchdog terminates the child above 512 MiB of output, so this is a soft disk budget that may overshoot between samples. Module collection is limited to 512 creation events; fetched geometry is limited to 512 draws per label and 8 MiB per vertex/index payload. Capture overhead changes timing; keep the visual baseline separate.

Select offline Battle, one human in yellow slot zero, CPU opponents and Field of War 1. Keep Native 100% rendering and FXAA off. Record the camera, tank position and aim in a screenshot; repeat manually on the other machine. A shared seed does not establish lockstep across machines. Capture the following phases with unique repetition suffixes:

```sh
python3 scripts/flamethrower_capture.py request --output analysis/rendering/flamethrower/reference-01 --label idle-1
python3 scripts/flamethrower_capture.py request --output analysis/rendering/flamethrower/reference-01 --label flame-start-1
python3 scripts/flamethrower_capture.py request --output analysis/rendering/flamethrower/reference-01 --label sustained-flame-1
python3 scripts/flamethrower_capture.py request --output analysis/rendering/flamethrower/reference-01 --label release-1
```

Arm idle after startup while not firing. For flame-start, press ordinary Fire immediately after issuing the request. For sustained-flame hold ordinary Fire before issuing the request and through completion. Release Fire before the release request. Labels mark operator-selected phases; the tool does not synchronize input or infer the phase from the pixels. Repeat sustained fire at least twice. The helper uses the native grant, expiry and projectile paths. Completion requires all three markers plus nonempty initial state, scope and whole method records. A timeout preserves partial evidence and requires a new label. Exclusive request locking prevents two terminals from overwriting an active request.

The manifest records source revision, tracked diff hash, build metadata hash, executable/title hashes, platform, settings and selected environment. Untracked tool changes are not represented by the Git diff hash, so final paired captures must use a committed revision. The title hash identifies private local input and does not upload it. After gameplay, inspect the smoke summary:

```sh
python3 scripts/flamethrower_capture.py report --output analysis/rendering/flamethrower/reference-01
```

Require `native_grant: true`, and after firing `native_projectiles: true`. Retain startup lines reporting Vulkan device and window swapchain dimensions. Those dimensions are the drawable extent, which may differ from logical macOS window size. Record loaded MoltenVK version, macOS version and chip/GPU from the Mac runtime log and System Information; an absent log field must remain explicitly missing. Copy matching Linux driver information from its startup log. Keep original failing cache evidence before any clean-cache experiment.

Ingress captures retain guest state/constants and content-hashed raw sampled textures on each draw, including changing bytes at reused addresses. Scene-armed texture uploads retain decoded RGBA including alpha when available, with at most 96 unique address/content combinations per label; compressed uploads retain DDS blocks. A cached texture that is not uploaded again will still have ingress raw bytes, but may lack a new decoded upload record. The GPU directory records the actual SPIR-V passed to successful engine shader-module creation and maps module handles to content hashes. Scene draw records pair those module handles with the engine pipeline ID, topology and fetched vertex/index payloads. These are pre-submission observations; a draw may subsequently be rejected by target validation. Guest draw ordinals and engine draw ordinals are different and must be matched using content/state. Host handles are process-local. Shader generation or pipeline failures remain in startup logs. Intermediate color/depth readback is intentionally a separate intrusive experiment, armed only after identifying a relevant draw in Step 6. Do not treat these ingress and engine-input captures as a full GPU replay or proof of shader execution. Keep all captures, shaders, title input, saves and entitlement files private under ignored `analysis/`.
