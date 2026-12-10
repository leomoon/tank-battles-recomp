# Online Campaign reimplementation

Development starts at `b051a1c5e4945813b87c8f584a0fb2af7090857f` on `campaign-coop-rework`. The first attempt is preserved at `archive/campaign-coop-first-attempt` (`3c8b3cb`). Step 1 baseline work is complete. Online Campaign integration is not implemented on this branch yet. No RPCN server change is required.

## Baseline identity

The clean executable SHA-256 is `d3246c1337da7a27ea78a6994218b1cf58ebe82a6d1b63affd37bd3ebbff541e`. Its sources were freshly generated with the baseline toolchain; the configured PPU directory is `analysis/campaign-coop-rework/solo-baseline/recompiled`. The build has developer diagnostics enabled. The private `build-identity.json` records the EBOOT digest and hashes of 85 generated PPU/SPU files. The executable is stripped, so test workers must not assume it has symbols for guest-memory inspection.

The baseline freezer now resolves `RECOMP_DIR` from CMake rather than assuming the checkout's `recompiled/` directory. This matters because the checkout still contains generated code from the archived attempt. A source revision alone does not establish binary provenance.

## Native observations

Fresh solo Campaign follows Single Player, chapter/mission selection, camouflage selection, populated briefing, chapter/mission intro and gameplay. The timer remains at 120 during the intro. Start opens Resume, Restart Level, Options and Quit. The subsequent run reached a retry with two remaining lives. Native Mission 1's enemy stays in place and rotates its turret. The local two-player run subsequently completed Mission 1 through player-two shots, with one kill, one destroyed structure, 76 seconds remaining and 8,250 total points. The final debrief populated all labels and values after its animation.

A separate native local two-player run uses two SDL virtual devices in an external test preload. The Two Players entry becomes available, both camouflage widgets appear, player-one confirmation locks only its widget, and player-two confirmation starts loading. Player two's confirmation at the loaded briefing leaves that panel open. Player-two confirmation at the completed debrief also leaves that panel open. Player-one Continue loads Mission 2, which enters its countdown without another briefing in the unchanged native flow. Online either-player dismissal and a briefing for every mission therefore both require explicit adaptations. Captures are private under `analysis/campaign-coop-rework/solo-baseline/`.

The test preloads are local controls fixtures, not gameplay changes or shipping dependencies. They do not mutate health, mission outcomes or objective state. The Steam Controller was subsequently connected and detected by SDL. Its arrival shifted virtual device indices; runs with that stale fixture mapping are excluded from survivor acceptance. The corrected mapping keeps the Steam Controller on local port 0 and one virtual device on port 1. The user completed gameplay after all automated axes were removed and physical controller access was restored. Exhaustive manual controller coverage of every menu was not observed; it remains a later input-regression acceptance case, not a reason to hold up baseline investigation. In Mission 2, both enemies moved and fired. Player two was destroyed while player one remained active, with three team lives still displayed and no immediate mission failure. The user subsequently completed Mission 2 with player two absent and player one alive. Read-only capture confirms only slot 0 remains with positive health, no enemies remain, and the native completion flag is set. The populated debrief shows two player-one kills, 90 seconds remaining, one structure and 10,150 points. This is user-assisted normal gameplay. A later natural failure returned the local session to Mission 2 with two remaining lives and active enemies; the capture interval does not establish whether timeout or death caused that particular failure. The existing input suite passes positional faces, axes, disconnect/reconnect, concurrent hotplug and keyboard fixtures.

## Online Battle reference

Both existing test accounts joined the same public room on `play.lmx.to` using the clean baseline. Field of War I ran with two humans and two CPU tanks. Paired captures show timer 77 on both peers, CPU scores 1,750 and 950, movement and projectile effects, at about 58–59 FPS. Both reached the natural debrief after the round. Capture windows were ungrouped. These are same-host correctness observations, not impaired-network or cross-platform acceptance. Private captures and logs are under `analysis/campaign-coop-rework/battle-baseline/`.

## Reuse boundary

Reuse authentication, friends, invitation picker, Matching2 room operations, signaling, peer UDP, native roster and controller wrappers. Native Battle compact packing (`func_0016D6D0`) covers four controller slots and clears remaining commands at `0x0016D788`; expansion (`func_0016C59C`) creates execution commands through `func_00173914`. Campaign requires enemy controller coverage through slot 15. Local device port, human slot, RPCN member identity and actor controller ID must remain distinct.

The archive extended those compact frames and restored AI movement but later desynced in Chapter 1 Mission 5. Identical input samples are insufficient evidence of identical simulation state. The new integration must compare consumed simulation ticks, update delta, RNG domains, actor lifetime/order, damage and objectives before implementing the complete UI flow.

Campaign retains its cooperative rules. Battle's competitive survivor path in `func_0003F8E0` must not decide Campaign success or failure. Mission transition identity comes from one host-authored lifecycle, not local object pointers or independent room-message delivery. Native scene requests, debrief confirmation, retries and pause must pass through that owner.

## Step 1 completion and evidence limits

The user confirmed that native local Campaign works and accepted that baseline on December 10, ending further repetition of native gameplay tests. Step 1 is complete on that basis together with the recorded fresh-build, solo/local and two-account Battle observations. This is baseline acceptance only. Online Campaign implementation and its full regression matrix still require their later steps.

| Case | Evidence/status |
| --- | --- |
| Clean executable and generated inputs | Recorded executable/EBOOT digests, configured source directory and 85 generated file hashes; no archived Campaign hooks in the fresh lift. |
| Solo selection, briefing, intro, gameplay and pause | Observed in the clean build; captures retained privately. Solo victory was not separately replayed after the successful local tests. |
| Local independent tank confirmations | Both native widgets observed and independently confirmed. |
| Local player-two objective completion | Mission 1 passed with one player-two kill, 76 seconds and 8,250 points. |
| Local player-two-dead/player-one-completes | User-assisted Mission 2 passed; actor-state capture and 10,150-point debrief retained. |
| Local player-one-dead/player-two-completes | Player-one death with surviving player two was captured in Mission 1; completion in that attempt was not observed before timeout. Native local correctness is accepted by the user; the online reverse-survivor regression remains mandatory. |
| Failure/retry | Native zero-time mission history and a fresh attempt observed; shared remaining lives decreased. |
| Results and progression | Populated native debrief, player-one Continue and next mission observed. Player-two confirmation does not dismiss native briefing/debrief; unchanged Mission 2 omits another briefing. |
| Keyboard/controller access | Keyboard navigation and SDL fixtures pass; Steam Controller is detected and manual gameplay works after test axes are removed. Every-menu manual focus coverage is not claimed. |
| Two-account Battle with CPUs | Same room, movement/fire, consistent sampled timer/scores and natural debrief observed on both peers using the existing profiles on play.lmx.to. |

Controls fixtures remain private under `analysis/`, preserve normal physical input when neutral, and perform no health/objective/timer writes. The read-only actor scan uses each current capture rather than retaining old actor pointers. Failed routing attempts and captures with the shifted virtual controller mapping are not successful survivor evidence. Existing keyboard, controller positions, hotplug and baseline provenance tests passed. All test windows were ungrouped.

The local planning checklist is excluded from Git. Step 1 commits include `b88daa0` (configured build provenance), `c8f5f5c` (initial baseline observations) and the completion record accompanying this update.

## Step 2: native integration map

This map was checked against the fresh baseline lift, not the archived patched `recompiled/` tree. Private extracted function bodies, call/continuation inventory and normalized damage records are under `analysis/campaign-coop-rework/step2/`. Addresses identify the supported EBOOT; generated chunk filenames are not stable identifiers.

### Input generation and admission

`OnlineController::Update` (`0x00048F30`) stores its actor/controller slot at `+0x30`, last command sequence at `+0x70`, inner local controller at `+0x74`, generated input at `+0x40` and applied input at `+4`. If an inner controller exists, it is updated through its native vtable and its 32-byte input is copied to generated input. The online path requests type-4 execution commands by slot using `func_0015BBF4` / `func_0015BADC`; it checks the command's sequence at `+0x48` before copying input from `+0x2c`. Thus ownership, generation, queued execution and applied state are separate observations.

Generated local input becomes a type-3 message before `func_001625A8`. The compact builder `func_0016D6D0` asks for type-3 commands for slots 0–3, quantizes the records, and clears remaining type-3 messages with `func_0015B924` at return address `0x0016D788`. The constructor allocates `0x50` bytes and initializes the four-slot packet. Campaign enemy slots 4–15 are genuinely outside that loop. Expanding the bound alone would overrun the original object and leave the receive path unchanged.

`func_0016C59C` invokes the original decoder `func_00172F60` four times, one per slot. A negative signed absent marker skips allocation. Present input creates a `0x4c`-byte execution object with `func_00173914`, preserving the slot and complete decoded input including sequence, and admits it through `func_00162028`. The type-4 constructor is different from a generic type-3 input clone. The host local path `func_00162618` checks native admission, clones through `func_0015AABC`, and calls `func_00162028` at return address `0x001626D0`. A future extension must prove the actual compact and local routes on both peers rather than copying generated input directly into wrapper state.

The command manager timestamps admitted records and associates the network-manager frame through `func_00162028`. A network header frame is therefore not automatically a completed Campaign simulation tick. Controller sequence checks, compact expansion, simulation entry and network frame advancement need distinct trace records.

### Reuse matrix and lifecycle boundaries

| System | Native boundary checked in clean lift | Integration decision and verification boundary |
| --- | --- | --- |
| Match entry | `func_000981F4`; calls native app/config getters and widget setup. | Select negotiated Campaign mode before native mission construction, while retaining the existing online connection. Do not overwrite mode continuously during play. |
| Roster | `func_00034EDC`; existing registry update used by the original online lobby. | Retain roster ownership; map local pad 0 to each peer's human slot. Validate freshness before actor construction without manually running a detached widget tree. |
| Round construction | `func_0009D704`; native online getter `func_0001918C`, Campaign initializer `func_0002AB1C`, mission strings and scene request calls. | Readiness must precede entry. Per-mission briefing presentation is an explicit adaptation, since clean Mission 2 demonstrably omits it. |
| Object construction | `func_00026AB4` and continuation `func_000287F0`; Campaign initializer `func_0002AB1C`. | Keep native content construction order and controller factory. Track actor creation/deletion generation; do not cache pointers across retries. |
| Controller registry | `func_0002D8AC` indexes 40-byte records, rejects IDs above `0x0f`. | Native supported controller range is 0–15. Audit content spawning before assuming placed actor counts cover all runtime lifetimes. |
| Round update | `func_000AAC5C` saves incoming `fpr[1]` to `fpr[30]` and tail-trampolines to `func_000AACD0`. | Observe both entry and continuation. A return from the first C function is not the end of the native update. |
| Shared round work | Continuation calls `func_0009D154`, then `func_0009FFF8` at return address `0x000AACE8` with the saved update delta; later branches inspect phase at state `+0x6d8`. | Trace before/after real simulation calls and record local UI/update delta separately. Do not normalize delta globally on the strength of a first-update log. |
| Local timing | `func_0009D154` samples and converts local timing; `func_0009FFF8` includes input/network/roster and update work with multiple paths. | These are not a proven single deterministic-tick boundary. Step 3 must distinguish the actual simulation path from UI/network servicing. |
| RNG | `func_0016C9B0` seeds domains 1 and 0 through `func_000F322C` with `0x670eea4c`; `func_000F2FC0` resolves the context. | Preserve initial seeds and record each domain's subsequent consumption and call site. Equal initial states do not establish equal later RNG consumption. |
| Death/outcome | `func_0003F8E0` counts the four competitive slots around `0x00040344`; one survivor takes `func_0002F91C` at return `0x000402D0`, zero survivors writes mission `+0x21`. | Keep competitive elimination out of negotiated Campaign. Campaign objectives, timeout and team defeat retain their native rules. Baseline verifies one partner can finish after the other dies. |
| Objective state | `func_0002DB30` scans mission objective records at 40-byte strides; `func_0002D8AC` resolves slot records. | Record objective predicates and mission terminal flags alongside actor deaths. Do not infer outcome solely from surviving human slots. |
| Scene transition | `func_000F015C` resolves a named native state and writes the pending state at scene `+8`. | Commit destination and generation before this mutation; consume one transition once. Observe delayed scene requests alongside debrief confirmation. |
| Pause and results | Native Mission 1 briefing, debrief, intro and pause menu observed in Step 1; update continuation contains their state/input branches. | Keep original assets/widgets; synchronize phase decisions and open the remote pause UI explicitly. Freezing only mission state does not present a menu. |

The content audit includes Tanks and Turrets among enemy controllers, and the broader archived content investigation identifies Blocks, Powerups, Mines, Dummies and Zones. These objects belong to native construction and update paths; they are not additional human controller slots. The baseline verifies moving/firing tanks and destructible terrain, while archived Chapter 2 Mission 1 probes supply pickup/weapon-change evidence. Turret fire, mine activation, zone predicates and dynamic spawns still need frame-aligned diagnostic coverage. No exact per-class hook is claimed without following its native vtable dispatch. This uncertainty is carried into Step 3, rather than assuming every actor is replicated by extending the input packet.

### Earliest available archived disagreement

Damage records were compared in order within each attempt, excluding local pointer fields from `source` and retaining the first stable projectile field. All five recorded damage events in Mission 4 (attempt 7) agree. In Mission 5 attempt 8, events 0 and 1 agree. Event 2 hits slot 7 with projectile `0x4f0`, health `0.00999999978` and damage `0.25` on both peers, but position differs: host `(6.56449795, -3.5762043)`, guest `(6.560606, -3.59125781)`. Original log lines are A:165200 and B:164087. This is the first observed mismatch in the recorded Mission 5 damage sequence, not necessarily the first mismatching simulation tick.

The next recorded damage is already a different event: the guest hits slot 6 with projectile `0x53b`, while the host's next recorded hit is slot 8 with projectile `0x584`. Later player positions and hits diverge substantially. Retry attempt 9 starts with identical recorded slot-5 positions but different projectile IDs (`0x604` versus `0x5ee`). Thus retry did not restore the same projectile identity history. The evidence does not identify whether those IDs are generated from a session-global counter or another mechanism; trace their allocation before choosing a reset policy.

Attempt-entry logs also differ in incoming delta: Mission 5 attempt 8 records approximately 0.05000000447 on the host and 0.03499392793 on the guest. Both recorded RNG context states initially match. Those samples are taken at independently entered updates and are not aligned simulation ticks. They support tracing timing and initialization, not a conclusion that replacing every delta with a constant fixes the desync. The last bounded compact-frame record is frame 11436; its process-wide quota ended before the later failure, leaving no complete frame-by-frame input proof for the decisive interval.

| Hypothesis | Evidence status | Required diagnostic |
| --- | --- | --- |
| Input loss or duplicate consumption | Four-slot loss was proven in the original implementation. The later sixteen-slot failure has no complete decisive input trace. | Record generated, packed, expanded and applied commands with slot/sequence and consumed simulation tick on both peers. |
| Update schedule/delta divergence | Different entry delta samples and earlier tick discrepancy exist; the third Mission 5 hit already has different positions. Causality remains unproven. | Record each actual simulation update's admitted delta, phase, input frame and before/after state. |
| RNG drift | Matching initial states are available, later consumption is absent. | Separate context domains and count/capture calls with the caller and tick. |
| Creation/destruction order | Retry's projectile IDs differ despite matching first hit position. Actor pointers are local and cannot be compared directly. | Capture stable creation serial, class, slot/generation and projectile spawn/hit/deletion order. |
| Delayed scene/control traffic | Earlier lifecycle races are proven in the archive; the final failure occurred mid-combat after initially agreeing damage. | Trace transitions with session/attempt and effective simulation boundary; do not treat receipt time as execution time. |

Step 2 is complete as a checked integration map and bounded diagnosis. The root cause of the archived Mission 5 divergence is still unresolved. Step 3's rolling, frame-aligned diagnostics are the gate before gameplay changes. Clean native anchor checks and the Step 1 captured native behavior support the selected observation boundaries; prospective per-class actor hooks require their own validation before being added.
