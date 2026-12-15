# macOS flamethrower rendering investigation

The reported failure is an invisible flamethrower effect on macOS. The user confirms that acquisition, firing sound and damage work. This is a user observation, not an agent measurement on a Mac. No renderer cause has been established.

## Diagnostic baseline

The investigation branch is `diagnostic/macos-flamethrower`, based on master commit `e7f441a582bab0fa6cfc748d9640b646a74eb28f`. The tracked tree was clean at branch creation. Existing untracked planning, server and documentation files were preserved. No release tag was changed and the production master branch remains unchanged. At the user's request, the opt-in forced grant was brought forward into the baseline work rather than waiting for a rare random pickup.

The separate Linux build is configured as Release with `TB_DEVELOPER_DIAGNOSTICS=ON`, `PS3RECOMP_RSX_VULKAN=ON` and the existing local lifted output. Both runtime and title compile definitions were inspected in the generated Ninja file. The title ELF is also explicitly supplied through `PORT_SPU_INPUTS`; a fresh configuration must include that input rather than relying on an older cache. The existing executable reports NVIDIA GeForce RTX 3060 and successful Vulkan initialization. The fresh source build completed successfully. Its live log also reports successful Vulkan initialization on the RTX 3060. The native grant reports the expected weapon and 7.500-second duration.

## Native behavior established by inspection

The ordinary pickup dispatch compares its configured weapon name with `flamethrower`. A negative duration argument selects the configured power-up duration, which is 7.5 seconds in the local title constants. The temporary-weapon grant preserves the original weapon name, equips the new weapon through the ordinary weapon factory, and initializes current, previous and initial duration values. The tank update subtracts elapsed gameplay time, clamps the remaining duration, and restores the saved weapon on expiry.

The weapon factory has a distinct Flamethrower implementation with Fireball projectile configuration and dedicated firing sounds. The Fireball virtual initialization path creates separate fire and trail particle resources. Those particles use their native definitions and texture bindings. The diagnostic override should call the validated native grant path once at a safe point, then use its normal lifetime and restoration behavior. It must preserve the factory, projectile and particle initialization paths.

Private evidence under ignored `analysis/rendering/flamethrower/step1/` records title identity, native addresses, disassembly, TOC string references, constants and relevant local asset definitions. These are title-derived investigation materials and are excluded from commits. This document contains conclusions only.

## Opt-in forced scenario

The separate branch includes `TB_DIAGNOSTIC_FLAMETHROWER=1`. Both runtime and title must be built with `TB_DEVELOPER_DIAGNOSTICS=ON`. The helper uses the native temporary-weapon grant for local tank slot zero, after the actor and its original weapon are initialized. It regrants through that native path on expiry or a changed weapon, and naturally grants after respawn without retaining stale actor pointers. It requires an offline profile and does not change shooting input or grant weapons to AI. Other local human slots are outside this initial scenario.

The caller context is copied for the native call. A temporary guest ABI string is placed in reserved stack space, then its bytes are restored. The ordinary weapon factory, damage, sound, projectile and particle logic remain responsible for firing. Production compilation removes the call at the title hook and compiles the helper as an empty stub; the diagnostic environment policy also blocks the selector.

The patcher validates the native update instructions before writing, is idempotent, and integrates into both the source and standalone consumer preparation paths. The packaged resource closure includes the helper and patcher. The current tests cover changed/ambiguous hook rejection, no-op synthetic input, policy OFF, absent selector, online rejection, other slots, dead actors, zero delta, call arguments, unchanged caller context, stack restoration, expiry and respawn. Packaged-header compilation succeeds with the helper both OFF and ON. A full packaged diagnostic player and Mac gameplay have not yet been tested.

## Verification status

The user confirmed that the forced flamethrower works. Linux visual evidence shows the flame stream in offline Battle on Field of War 1, using the yellow player tank and ordinary firing input (keyboard Z/Cross or W/R1, or the controller). Native logs confirm grants with `weapon=flamethrower duration=7.500 native=1`. An eight-second, 30 FPS video and screenshots are retained privately alongside the executable hashes and logs. The 7.5-second value is confirmed by native grant state and constants; an independent normal-pickup duration measurement was not performed.

The Mac symptom is confirmed by the user: acquisition, firing sound and damage work, while flame graphics are absent. Linux audio was enabled for the live session; the agent's saved video has no audio track, so it is not an audio measurement. Normal-pickup production acceptance remains required after the rendering fix. The map inventory also identified fixed flamethrower pickups in The Compound and another shipped Battle map, plus Chapter 5 Campaign missions, for later normal-acquisition checks.

Detailed RSX frame captures are being collected separately. No macOS renderer fix has been made or claimed. The native grant, captures and their overhead must be kept identical for the Linux/Mac comparison.
