# Online Campaign reimplementation

Development starts at `b051a1c5e4945813b87c8f584a0fb2af7090857f` on `campaign-coop-rework`. The first attempt is preserved at `archive/campaign-coop-first-attempt` (`3c8b3cb`). The feature is not implemented on this branch yet. No RPCN server change is required.

## Baseline identity

The clean executable SHA-256 is `d3246c1337da7a27ea78a6994218b1cf58ebe82a6d1b63affd37bd3ebbff541e`. Its sources were freshly generated with the baseline toolchain; the configured PPU directory is `analysis/campaign-coop-rework/solo-baseline/recompiled`. The build has developer diagnostics enabled. The private `build-identity.json` records the EBOOT digest and hashes of 85 generated PPU/SPU files. The executable is stripped, so test workers must not assume it has symbols for guest-memory inspection.

The baseline freezer now resolves `RECOMP_DIR` from CMake rather than assuming the checkout's `recompiled/` directory. This matters because the checkout still contains generated code from the archived attempt. A source revision alone does not establish binary provenance.

## Native observations

Fresh solo Campaign follows Single Player, chapter/mission selection, camouflage selection, populated briefing, chapter/mission intro and gameplay. The timer remains at 120 during the intro. Start opens Resume, Restart Level, Options and Quit. The subsequent run reached a retry with two remaining lives. Native Mission 1's enemy stays in place and rotates its turret. The local two-player run subsequently completed Mission 1 through player-two shots, with one kill, one destroyed structure, 76 seconds remaining and 8,250 total points. The final debrief populated all labels and values after its animation.

A separate native local two-player run uses two SDL virtual devices in an external test preload. The Two Players entry becomes available, both camouflage widgets appear, player-one confirmation locks only its widget, and player-two confirmation starts loading. Player two's confirmation at the loaded briefing leaves that panel open. Player-two confirmation at the completed debrief also leaves that panel open. Player-one Continue loads Mission 2, which enters its countdown without another briefing in the unchanged native flow. Online either-player dismissal and a briefing for every mission therefore both require explicit adaptations. Captures are private under `analysis/campaign-coop-rework/solo-baseline/`.

The test preloads are local controls fixtures, not gameplay changes or shipping dependencies. They do not mutate health, mission outcomes or objective state. Physical-controller manual acceptance is pending because the baseline logs report no physical controller attached. In Mission 2, both enemies moved and fired. Player two was destroyed while player one remained active, with three team lives still displayed and no immediate mission failure. Completing the objective after that death remains pending. A later natural failure returned the local session to Mission 2 with two remaining lives and active enemies; the capture interval does not establish whether timeout or death caused that particular failure. The existing input suite passes positional faces, axes, disconnect/reconnect, concurrent hotplug and keyboard fixtures.

## Online Battle reference

Both existing test accounts joined the same public room on `play.lmx.to` using the clean baseline. Field of War I ran with two humans and two CPU tanks. Paired captures show timer 77 on both peers, CPU scores 1,750 and 950, movement and projectile effects, at about 58–59 FPS. Both reached the natural debrief after the round. Capture windows were ungrouped. These are same-host correctness observations, not impaired-network or cross-platform acceptance. Private captures and logs are under `analysis/campaign-coop-rework/battle-baseline/`.

## Reuse boundary

Reuse authentication, friends, invitation picker, Matching2 room operations, signaling, peer UDP, native roster and controller wrappers. Native Battle compact packing (`func_0016D6D0`) covers four controller slots and clears remaining commands at `0x0016D788`; expansion (`func_0016C59C`) creates execution commands through `func_00173914`. Campaign requires enemy controller coverage through slot 15. Local device port, human slot, RPCN member identity and actor controller ID must remain distinct.

The archive extended those compact frames and restored AI movement but later desynced in Chapter 1 Mission 5. Identical input samples are insufficient evidence of identical simulation state. The new integration must compare consumed simulation ticks, update delta, RNG domains, actor lifetime/order, damage and objectives before implementing the complete UI flow.

Campaign retains its cooperative rules. Battle's competitive survivor path in `func_0003F8E0` must not decide Campaign success or failure. Mission transition identity comes from one host-authored lifecycle, not local object pointers or independent room-message delivery. Native scene requests, debrief confirmation, retries and pause must pass through that owner.

## Acceptance still pending

Successful solo mission completion and objective completion in both one-survivor directions, physical-controller acceptance and all new online Campaign gameplay remain pending. This document records observations, not release acceptance.
