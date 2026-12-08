# Online Campaign co-op

Online Campaign supports two updated recompiles, with one human player per computer. Host from Campaign → One player → level select using F2 or Select + Triangle; the guest accepts through Online Battle → Accept Invitation. The host chooses the mission and starts both players. On macOS, Cmd+2 also opens the shared Friends/invite dialog. Normal solo and genuine two-local-controller Campaign remain available. The implementation uses existing RPCN commands and direct UDP gameplay, with no server or Ansible changes. Cross-computer/platform gameplay acceptance is deferred to the user’s later builder test; current measured results below are local two-process tests.

## Title and entry points

The following addresses refer to NPUB30154 with decrypted EBOOT SHA-256 `31c0bba8b4cd6fc90a374b387c76e69c591081c0dc8fc8ee7b82e4fa3594c533` and module TOC `0x00AE26E0`. They describe the locally analyzed title, not a generic PS3 ABI. Generated translations and purchased assets are excluded from version control.

| Component | Confirmed title location | Meaning |
| --- | --- | --- |
| Application | Pointer at `0x00AF1B38`; getter `0x0001EFE0` | Scene at application `+0x20`, game mode at `+0x28`, Campaign chapter/mission indices at `+0x2C` / `+0x30`. |
| Main-menu event handler | `0x000CBE88` | Campaign selection writes mode `1`; Online Battle selection writes mode `0`. |
| Campaign player selector | Constructor `0x000D45C0`, events `0x000D4E88` | `single` and `coop` choices. Co-op availability checks local input devices 0 and 1 and each device's connected flag at `+0x604`. |
| Campaign configuration | Getter `0x0001F3A0`, scene `+0xFB8` | Selecting solo/local co-op writes `1` / `2` at configuration `+0x520`. |
| Input devices | Getter `0x0019F87C`, device lookup `0x0019E4A8` | Device records at manager `+0xE50 + port*0x608`; real pad polling updates their connected state. |
| Campaign chapter/mission selector | `0x000C6B1C` | Reached after choosing the human-player count. Camouflage selection uses `0x000BF630`. |
| Match state | Vtable `0x00A77918`; Enter `0x000981F4`, Update `0x000983A0` | Common loading state. Its update selects `StateRound` or `StateRoundOnlineInit`. |
| Round state | Vtable `0x00A779C0`; Enter `0x0009D704`, Update entry `0x000AAC5C` | Campaign initialization reads mission metadata from scene `+0x1D18`, then resolves chapter/mission data. `0x000AACD0` is an update continuation, not a separate safe entry point. |
| Online round initialization | Vtable `0x00A779F8`; Enter `0x000ADB34`, Update `0x000AD394` | Existing peer readiness/loading path to retain. |
| Online session flag | Network object pointer at `0x00AFCDF0`, byte `+8`; getter `0x0001918C` | Separate from the application's Campaign/Battle mode. Changing the menu mode alone does not negotiate a session. |
| Actor controller binding | `0x0004B6C8`; actor controller pointer at `+0x3A0` | Tests the online-session flag. The online branch binds through the existing player/controller registry and creates an `OnlineController` wrapper around the actor controller. |
| Controller factory/update | Factory `0x0004AC8C`, vtable `0x00A76AC8`, Update `0x00048F30` | Factory selection includes online and local controller paths. Online update reads the network player registry and, for a locally owned player, resolves the existing input device. |

The online-session flag and game mode being separate makes a reuse experiment possible. It does not prove that the original online actor registry can represent the Campaign enemy roster, objectives, or progression.

## Original synchronization and investigation gaps (historical)

| Area | Existing mechanism to retain | Campaign proof still required |
| --- | --- | --- |
| Accounts, rooms, invitations | `rpcn/client.cpp`, `matching.cpp`, `matching_room.cpp`, `basic.cpp`, `basic_wire.cpp` and current Friends UI | Negotiate Campaign mode, selected mission, exactly two humans and compatible clients. |
| Peer traffic | Existing signaling and `peer_udp.cpp`; native title datagrams | No replacement transport or replication protocol is justified by the entry-gate restriction. |
| Human input and actor ownership | Original online actor-controller binding and player registry | Bind the two Campaign player actors to different peers, with one local pad per computer. |
| AI | Existing `OnlineController` can wrap another actor controller; Battle already supports AI | Determine how Campaign enemy actors enter the online registry, which peer drives each AI controller, and whether turret controllers use the same path. |
| Simulation timing | Original online frame/header handling and current guarded render recovery | Preserve simulation progression and validate equal movement speed; matching completed-frame rates alone are insufficient. See [Online correctness testing](ONLINE_CORRECTNESS_TESTING.md). |
| RNG | Existing `MSG_RANDOM_SEED` message and `RandomContextLehmer`; online initialization calls `0x0016C9B0` | The traced initialization resets the two RNG contexts through `0x000F322C` with seed `0x670EEA4C`. Preserve this path and verify Campaign scripts do not consume authoritative random state independently. |
| Projectiles, terrain, pickups and damage | Original Battle simulation and its event stream | Compare actual effects on both peers. Shared classes and identical maps alone do not prove synchronization. |
| Campaign objectives and outcome | Original Campaign round logic and local co-op results | Identify additional state not carried by Battle, including shared lives, success/failure and mission transitions. |
| Saving | Original Campaign save path | Host progress ownership and guest save preservation are implemented; see the progress-ownership validation below. |

The decrypted first mission contains two player tank placements, one enemy tank and blocks. Across Campaign mission maps, the object classes include `Tank`, `Block`, `Dummy`, `Powerup`, `Turret`, `Mine` and `Zone`. Therefore a successful first-mission experiment must not be generalized to all Campaign missions without checking turret, mine and zone/objective behavior. Campaign tank templates share the normal tank/template format but use distinct enemy behavior parameters.

## Initial development probe (historical)

The disposable probe retains Online Battle room creation, peer connection and the original online-session flag, then switches the common `StateMatch::Enter` boundary to Campaign mode and two human players. Chapter/mission indices default to zero. It is opt-in only in a developer build and modifies no RPCN server configuration or protocol. This deliberately tests the existing machinery before designing additional messages.

`scripts/campaign_coop_probe.py` verifies the EBOOT hash and original match-entry instruction anchors before touching generated sources. Apply is idempotent; restore removes only its delimited insertion and preserves other title patches. Both peers must be manually configured for the same mission. The script is intentionally absent from normal preparation and release workflows, and its injected code is compiled out when `TB_DEVELOPER_DIAGNOSTICS=OFF`.

```sh
# After normal title preparation/configuration, before the developer build:
python scripts/campaign_coop_probe.py apply recompiled --elf /path/to/EBOOT.elf
# To inspect natural pickups, select zero-based chapter 1, mission 0 instead:
python scripts/campaign_coop_probe.py apply recompiled --elf /path/to/EBOOT.elf --chapter 1
# Set this only for each disposable test process, then create/join Online Battle:
TB_CAMPAIGN_COOP_PROBE=battle-to-campaign ./build/TankBattlesRecomp /path/to/EBOOT.elf --rpcn-profile /private/test-profile.ini
# Restore the generated source and rebuild before returning to ordinary play:
python scripts/campaign_coop_probe.py restore recompiled --elf /path/to/EBOOT.elf
python -m unittest discover -s scripts -p test_campaign_coop_probe.py
```

The probe runs as two ungrouped Linux windows with `RelayDiagA` and `RelayDiagB` on `play.lmx.to`, separate writable profiles, and the existing same-host UDP test adapter. Same-host testing is not cross-machine or cross-platform acceptance. Test control uses per-process guest input; native SDL controller handling is retained. Local captures and detailed traces live under `analysis/campaign-coop/step1/`.

## Initial two-peer findings (historical)

The first-mission probe loads the same Campaign briefing and three tank actors on both peers while keeping the existing online connection. Each account controls its own human tank; controlled movement and shots appear on both views. The invited player kills the enemy and both peers show mission success with the same player-two kill count. Both windows display approximately 59 to 60 completed FPS in this observation. A timeout also returns both to the same mission briefing and reduces the shared remaining tries from three to two. These observations support reuse of the existing actor controller and gameplay transport, not a replacement simulation protocol.

The initial probe identified two concrete gaps, with implementation and validation status recorded below:

- The first success debrief awards the host 43 remaining seconds and 4,800 points, while the invitee receives 44 seconds and 4,900 points. Kill counts agree. Final mission time and rewards therefore need explicit authority; the cause of the timer difference has not yet been isolated.
- Continuing from debrief can load different Campaign maps on the two peers. The existing Battle session does not by itself establish agreed chapter/mission progression. A common readiness barrier must carry and verify both Campaign indices before scene initialization.

The first mission has no placed pickup and its enemy template specifies no death pickup. A pickup claim therefore requires a different natural mission, rather than adding a fabricated pickup to the first map. Chapter 2 Mission 1 contains rocket-launcher pickups and destructible sandbag blocks and was used for the terrain/pickup probe.

The Chapter 2 Mission 1 probe verifies natural rocket-launcher pickup collection by both human roles, weapon changes and sandbag destruction visible on both peers. The shared score increases from 0 to 500 after both pickups and to 650 during the subsequent structure-destruction observation. These are actual mission objects; no synthetic pickup or damage event was injected.

A controlled comparison during a retry measures 60.02 host / 59.67 invited completed FPS. A one-second right input moves the host's tank on both peers; after queued movement settles, both guest actor positions are exactly `(-25.335899353027344, -8.5760498046875, 0)`. The intervening asynchronously sampled positions differ during movement, so those samples do not establish frame-exact agreement. The host's patrol enemy remains stationary during this bounded sample; patrol behavior and later AI variants still require broader validation.

Live controller records confirm the existing authority model. All three tanks have `OnlineController` vtable `0x00A76AC8`. Slot 0 has an inner `GamepadController` (`0x00A76AF8`) only on A; slot 1 has an inner gamepad controller only on B. Enemy slot 4 has an inner `AITankController` (`0x00A773D8`) only on A. Remote wrappers have a null inner controller and consume the original network controller stream. Thus the existing actor registry already represents an enemy beyond the four human Battle slots. `OnlineController::Update` takes message type 4 keyed by controller slot, copies the received control state from message `+0x2C`, and applies it through the existing controller abstraction. Projectiles, terrain, pickups and damage continue through the original simulation; the observed gameplay effects do not justify a new per-object replication protocol.

## Reuse decision

Retain RPCN authentication, friendships, rooms, invitations, signaling, peer UDP, the original frame/readiness and RNG paths, actor registry, online controller wrapping and the original Campaign simulation. The bounded two-peer prototype establishes a viable first-mission gameplay path, with natural terrain and pickup coverage on Chapter 2 Mission 1. This completes the investigation gate, not release acceptance.

Add a thin Campaign session layer to negotiate mode/capability, chapter/mission and two-human ownership. Give the host authority over final time/rewards and mission transitions, and extend the existing readiness barriers before loading. Validate campaign turret/mine/zone behavior and progress ownership before enabling the feature normally. The observed timer discrepancy motivates host-owned completion time; no pacing change is justified by the near-60-FPS samples.

The investigation captures and `state-comparison.json` / `controller-ownership.json` are local evidence, not release assets. Captures `A/mission-success.png`, `B/mission-success.png`, and both `mission1-debrief.png` files under the local investigation directory preserve the observed success and timer/reward disagreement.

## Campaign session negotiation

The client session layer reuses stock RPCN binary attributes and Basic invitation attachments. It adds no server command, dependency, database field, configuration or deployment change. `rpcn/campaign_session.h` defines the bounded metadata codec and identity-scoped selection state; `select_campaign` prepares a fresh host selection for the subsequent existing Create Game operation. Production Campaign UI routing is a separate implementation step.

Campaign metadata is 24 bytes: magic `TBCP`, format version, Campaign mode, zero-based chapter/mission, exactly two human slots, reserved byte, metadata length, required capability bits and a nonzero session nonce. Room internal attribute `0x58` and external attribute `0x56` carry this metadata. Existing title attributes are preserved; a collision with the reserved IDs fails instead of overwriting title data. Campaign rooms request exactly two slots and retain the existing hidden/private-room flag, including during title room-data updates.

Member attribute `0x59` wraps the title's original member data with the session capability. The adapter unwraps it before exposing member data to the title. The 128-byte RPCN member-attribute limit is enforced, and a joined Campaign room must contain no more than two members with matching capabilities. An incompatible joining member closes the owned Campaign session through normal leave/closure handling because the existing server protocol has no kick operation. Battle rooms retain their existing four-player capacity and request encoding.

Basic Campaign invitations wrap the original opaque title attachment with the selected mission, nonce, exact room ID and a two-minute expiration. Validation runs at receipt and again at acceptance/send confirmation. The native attachment bytes are restored before delivery to the guest. A different room, expired metadata, unsupported version or incompatible room reply cannot start Campaign gameplay. Account/server generation changes, replacement selections and local epochs invalidate old work; a successful late join leaves the obsolete room without binding a replacement session. Campaign create/join requests use the existing generation/deadline-aware RPCN submission path and bounded completion handling.

The focused fixtures exercise metadata parsing, incompatible members and third-member denial, exact-room invitation acceptance, original attachment preservation, expired/unsupported invitations, late join cleanup, and existing Battle room/invitation/Manage Friends behavior. End-to-end gameplay and progression remain separate from these adapter checks.

## Campaign level-select invitation flow

The original Campaign player selector remains unchanged. Two players retains local co-op and its real local-controller checks. One player reaches the normal solo chapter/mission selector without creating an online room. On that solo level-select screen, Select + Triangle or F2 opens the existing Invite Friends flow for the highlighted chapter and mission. Manage Friends, text entry, keyboard/controller mappings and the original invitation attachment remain shared with Battle.

The guest uses the existing Online Battle menu's Accept Invitation action and its existing picker. A negotiated Campaign invitation routes the guest into the original Campaign level selector, displays the agreed initial chapter/mission and shows a waiting-for-host toast. The guest can use Back and Friends but cannot change the mission or independently confirm a start. The host starts both clients through the original readiness/loading barrier; subsequent missions use the validated progression exchange described below.

An active Campaign is never silently replaced by accepting another invitation. The client requires leaving the current session through the existing Back flow first. Cancelling or failing an outgoing invitation before another member joins tears down the abandoned room through the title's original network cleanup and restores solo level select. Cancelling a picker after a guest has joined keeps that existing peer. Pending callbacks and this cleanup are scoped to the Campaign epoch.

`campaign_ui.cpp` owns title-specific menu inspection and guest calls. `rpcn/campaign_ui_bridge.h` lets the existing Basic adapter route the shortcut and guest input to that title adapter; game-free runtime consumers leave the callbacks unset. The adapter inspects the current visible menu tree with bounded traversal, checks Campaign mode and solo player count, and preserves ordinary Battle/local controls. `scripts/patch_campaign_ui.py`, called by the existing preparation patcher, validates the level-event function `0x000C7984`, level constructor `0x000C6B1C`, and connection-menu event function `0x000B495C` before writing any generated source. Campaign guests use the existing level constructor in place of Battle's waiting-lobby constructor. Campaign labels are selected locally without disabling the online-session flag.

Room creation and exact-room joining retain the bounded establishment deadline. Once a room is bound, ordinary room operations receive fresh operation deadlines; an old invitation deadline must neither expire an established room nor turn a later metadata update into a timeout. An ordinary room-operation error is delivered to the title without discarding the Campaign identity. The regression fixture binds a session just before its establishment deadline, passes that deadline and verifies successful and failed subsequent room updates preserve the established session.

Two ungrouped Linux test clients with isolated profiles verify the solo-level-select shortcut, the existing send/accept pickers, arrival at the same Campaign selector, blocked guest mission/start input, guest Back, and cancel-to-solo followed by a fresh invitation. Local screenshots and state captures are under `analysis/campaign-coop/step3/`. The native overlay fixture compares send, accept, room and Friends panel bounds at matching drawable sizes from 320 by 180 through 3840 by 2160; Campaign adds no new window constraints or replacement dialog geometry. Physical two-controller local play and cross-platform acceptance are not established by these same-host tests.


## Negotiated gameplay checkpoint

The host's normal Campaign confirm now waits for the original matching widget's start/readiness exchange before both players enter camouflage selection. Its Battle lobby widget stays outside the GUI tree and is deleted through the owning selector's lifetime hook. Running that private protocol must preserve the visible selector's in-flight transition flag; clearing it every frame prevented the original confirm transition from completing. The unused Battle countdown is kept hidden on the Campaign selector.

At match entry, the adapter refreshes the original online player registry and enables two-human Campaign simulation only for the negotiated ready pair. The original online-controller update retires an inherited local gamepad when that human slot belongs to the remote member. Local slots, AI controllers, solo Campaign, local co-op and ordinary Battle keep their original ownership rules. This prevents a local pad left over from Campaign setup from controlling the remote tank.

Either player can confirm the mission briefing for both peers. A bounded 24-byte control envelope uses stock Matching2 room messages to announce guest readiness, request dismissal and publish the host's release. The host releases only after both have reached briefing; each peer then executes the original briefing dismissal and post-briefing countdown. Messages are tied to the negotiated session nonce, round generation, chapter, mission and authenticated room member. Only the host may release the barrier. One early status for the immediately following round may be retained; stale or unrelated messages cannot dismiss a later briefing. The adapter does not replace the title's input, actor or RNG protocol.

Some native Campaign missions provide no custom prologue sprite or chapter-instructions sprite and normally skip briefing. Online Campaign shows a briefing for every mission: missing paths reuse the current chapter's original first-mission briefing assets, while nonempty mission-specific paths are preserved. This adds no game assets to the repository and does not change the native mission definitions or saves. The shared dismissal barrier still controls the original countdown on both peers. Solo/local Campaign retains its original briefing behavior.

The native mission object stores remaining mission time at offset `+4` and the separate pre-game countdown at `+0x14`. The host-owned final-time envelope uses the former. The host waits for the stock RPCN send acknowledgement and the guest accepts only the current room owner's matching outcome before the completion hook proceeds. Focused fixtures cover the codec, owner checks, stale rounds, duplicate messages, briefing dismissal from either role, native menu transitions and inherited controller cleanup.

Two fresh ungrouped Linux clients reached gameplay through the normal Campaign invite/start flow. During manual testing on December 7, 2026, the user confirmed that both countdowns and displayed timers were synchronized and that both players could move. This is a development checkpoint, not completion of the gameplay acceptance campaign: representative missions in both host assignments, final reward agreement, progression, pause/save ownership, bounded lifecycle recovery and packaged builds still require the remaining implementation steps. The focused tests do not establish separate-computer or cross-platform acceptance.

## Gameplay and final-time validation

The first mission now reaches identical native debriefs in both host assignments. With A hosting, the invited player kills the enemy and both peers show 78 seconds remaining, one player-two kill, a 7,800-point time bonus and 8,300 total points. With B hosting, the invited player again kills the enemy and both peers show 103 seconds remaining, one player-two kill, a 10,300-point time bonus and 10,800 total points. The completed mission objects hold exactly the same final float on both computers in each pair: 78.5557861328125 and 103.96280670166016 seconds respectively. These are two ungrouped Linux processes with isolated profiles and the existing same-host UDP test adapter, not a separate-computer test. No positions, health, mission outcomes or timers were edited to produce those results.

The native Campaign mission object, rather than only the outer match state, identifies each attempt. A timeout can allocate a new attempt internally without another outer RoundEnter. The first Campaign update for a new object starts a fresh bounded message generation and clears the preceding release/result; repeated polls of that object retain its generation. Completion additionally checks that the current object and both mission indices still match that attempt. This prevents a failed retry from automatically dismissing its briefing or reusing a previous zero-second result. The fixtures cover this internal retry path as well as stale, duplicate, wrong-owner and wrong-mission messages.

A three-window comparison with untouched offline solo Campaign confirms that a 120-second timeout naturally fails the first mission and returns to briefing with one fewer try after approximately five seconds. Preserve that native rule. The warning immediately before timeout is not evidence of a co-op-specific restart.

Chapter 1 Mission 2 provides the additional two-enemy comparison in both host assignments. Local and remote human ownership and host-only AI ownership are retained, guest movement and shots affect both views, and the B-host run reaches Mission Succeeded on both peers after the guest kills both enemies. The A-host comparison includes natural timeout and retry. The earlier Chapter 2 Mission 1 probe supplies natural pickup, weapon-change and destructible-terrain evidence; the first two missions contain no placed pickup. These representative checks do not establish every later turret, mine or zone mission. A rebuilt first-mission session additionally verifies that natural timeout returns both peers to a paused 120-second briefing, remains paused without input, and resumes both after guest-only confirmation.

Completing that rebuilt retry produces identical debriefs with 44 seconds, one player-two kill, one destroyed structure and 5,050 total points. Both mission objects contain exactly 44.06655502319336 seconds. The preceding failed attempt remains in the native history at zero, so this also checks that its completion value cannot leak into the next attempt. The regular Campaign update also establishes the same generation if no briefing poll has occurred. The later per-mission briefing fix, progression, shared pause, save ownership and lifecycle recovery are described below; packaged acceptance is checked separately.


## Mission progression, pause and progress ownership

The host owns the highlighted chapter and mission in the original Campaign selector. The guest follows that selection and cannot start independently. Selection and Continue use a bounded stock RPCN room-message exchange: host offer, guest validation/readiness, then host commit. Either player can confirm debrief Continue for both screens. A guest confirm requests the shared transition; it cannot select a different mission or commit a transition itself. An early confirm is retained until the matching offer arrives, and repeated confirms do not produce repeated requests or level increments. Both indices are checked against the native Campaign mission tables before loading. A successful mission advances exactly one level within the current chapter while levels remain. Only the native last-mission boundary advances to the next chapter. Terminal failure and final completion retain the native title flow.

Each committed Continue is consumed once for the actual mission object. The original debrief can update again while its asynchronous scene change is pending; replaying the commit there previously incremented the host twice, producing different maps. Native UDP peer scene requests can also overtake the RPCN progression commit and bypass the debrief hook entirely. The scene-request adapter holds those requests until the matching committed chapter and mission are available, applies that destination before native mission construction, and preserves the requested native state and loading handshake. Repeated confirms, duplicate polls and late packets cannot authorize another increment. A new actual mission object resets the local latch and starts a new round generation, including internal timeout retries that do not re-enter the outer match state.

Opening the native pause menu on either peer pauses both simulations. Closing one menu resumes play only when neither player still requests pause. The host publishes canonical pause state; the guest cannot impersonate that authority. The Friends overlay continues to use the existing overlay behavior and is not treated as the native pause menu. Pause messages carry the session and mission generation and reject stale sequences.

The host keeps the original Campaign autosave path and owns completed Campaign progress. The invited player sees the shared mission results but retains their existing native solo/local progress payload. Before the guest's first match, the adapter snapshots the title's 504-byte persistent block. The native save callback still allocates and completes normally, but both serialized payload copies use that snapshot during the guest session. On leaving the session, the snapshot is restored before later native autosave scheduling. This preserves the complete native payload rather than inventing a second save format. The adapter does not add trophy unlocks, replace leaderboard calls or change their existing implementation.

Two ungrouped Linux clients have now completed consecutive native victories and advanced from Chapter 1 Mission 1 to Mission 2, then from Mission 2 to Mission 3. Both peers held indices `[0, 1]` after the first Continue and `[0, 2]` after the second. At the original host-only checkpoint, guest-only Continue remained at the first debrief until the host confirmed. That input policy has since been changed to shared debrief dismissal from either player; the host still owns the single authoritative commit. The second victory followed a natural timeout/retry, with identical final time 81.22222137451172 seconds on both peers. Separate live checks verified shared pause and resume initiated by either player. The host's native save changed after each victory; the guest's save remained byte-for-byte identical to its pre-session file. Fresh offline processes reloaded both saved payloads exactly, including all four changed host bytes and the guest's untouched baseline. Focused fixtures cover chapter/final boundaries, repeated Continue, malformed tables, stale mission messages, both serialized guest copies and restoration before subsequent solo saves. Cross-computer/platform acceptance and bounded disconnect recovery remain separate work.


## Session recovery and intentional exits

A confirmed partner departure or failed Campaign control exchange opens one Campaign panel using the same picker geometry and input ownership as F2. The host chooses whether to continue solo from the original level selector or return to the main menu. The guest returns to the main menu when the host leaves. The adapter does not turn a departed remote tank into an independently running local mission: it uses the original network teardown and scene transition, neutralizes the abandoned session, preserves native completed saves and then starts any solo mission normally.

Ordinary delayed gameplay packets remain on the existing transport recovery path. They do not create a second Campaign session or imply that a room member has departed. Control sends retain their five-second request timeout; a confirmed mission/briefing transition or final-result wait also has a non-extending 30-second budget. Waiting for the player to read an unconfirmed briefing or choose a mission does not start that budget. Session epochs, authenticated member IDs, mission rounds and message sequences prevent old control packets from affecting a replacement session.

Intentional Back from the original Campaign selector and the native match exit retire the local Campaign state without reporting a remote departure to that player. A peer that actually loses its partner still gets the single return choice. Ending an online session cannot let an old result or briefing proceed as solo; a fresh solo round explicitly restores ordinary native behavior.


The recovery path also consumes the existing signaling adapter's terminal unreachable event. Each signaling activation captures its Campaign epoch; an old connection failure cannot terminate a newer session or erase a newer recorded failure. Normal deactivation and destruction do not manufacture an unreachable event. This reuses the existing transport timeout and callback decision rather than adding another gameplay-packet timer.

Live ungrouped checks covered guest departure from shared level select, immediate reinvitation, host departure during the start sequence, guest departure at debrief and guest departure during the following mission. The host's Continue Solo choice returned to the original selector; a new solo mission then dismissed briefing and advanced its ordinary mission clock without online barriers. The guest's return choice reached the main menu without a repeated panel. The host's completed 10,850-point Mission 1 score remained in native saved data, and the guest retained its original save hash. The user confirmed the shared-debrief change, and the following capture showed both clients at Chapter 1 Mission 2. These are local two-process checks against the existing RPCN service, not cross-platform or impaired-network acceptance.


## Next-mission scene ordering and per-mission briefing validation

The native scene-request race and missing briefing assets are separate issues. A live guest-only Mission 1 debrief confirmation now loads Chapter 1 Mission 2 on both peers. Both clients visibly display the populated native briefing with its Continue button, and their mission clocks remain exactly 120 while the screen is open. A single host confirmation dismisses both panels and starts both native countdowns. The later sample records 98.9785 / 98.8285 remaining seconds in sequential reads, with the same mission indices, actor roster and active gameplay. Mission 1's final time is exactly 100.57391357421875 on both peers. No new briefing confirm was injected before the held-panel captures. These are ungrouped Linux instances with isolated accounts/profiles and normal gameplay input; real cross-computer acceptance is still deferred until successful builder CI.


## Packaged build validation

Production manual CI [47980470267](https://github.com/leomoon/tank-battles-recomp/actions/runs/47980470267) builds commit `28ca989` with developer diagnostics disabled. All Linux, Windows and Apple Silicon macOS builders passed, as did the macOS consumer, Linux consumer and both Windows consumer runners (2022 and 2025). The jobs verify packaged runtime relocation, title-adapter linkage, builder resource closure, native RPCN fixtures and building/starting game-free synthetic players with bundled tools. They do not replace purchased-game cross-platform Campaign acceptance, which the user deferred to their subsequent builder test. A controlled Campaign impairment/performance comparison also remains open.
