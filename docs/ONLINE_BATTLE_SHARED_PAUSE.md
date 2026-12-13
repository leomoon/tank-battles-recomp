# Online Battle shared pause

Shared online Battle pause is not implemented yet. The intended behavior is that any of 2–4 connected human players can pause or resume everyone, each client presents its appropriate native menu, and only the owner can restart or change level. CPUs are actors, not barrier participants. Campaign keeps its existing coordinator until a separately verified integration is available.

## Step 1: Verified native baseline

The December 13 baseline uses source `f40e180`, a freshly rebuilt executable with SHA-256 `999940116a44597bf2929716e12eddb1c62bf3b11912fcea57c2fa294a1e0df6`, and the configured native output at `analysis/campaign-coop-rework/solo-baseline/recompiled`. The archived root `recompiled/` directory is not the source of this analysis. Developer diagnostics are ON for these private observations; production builders remain OFF. Executable/content/generated-source identities and raw evidence are private under `analysis/battle-shared-pause/step1/`.

The tests use ordinary menu, stick and keyboard inputs and read-only parent-process inspection. They do not write health, outcomes, RNG or scene flags. Both test accounts retain keyboard and SDL controller support, and game windows are ungrouped. Scripted keys are cleared and axes files removed after each test. These scripted checks do not establish physical-controller coverage.

### Local Battle, one human and three CPUs

Field of War I, Deathmatch, five lives, 120-second pre-bomb timer and Normal AI were selected through the native UI. The initial briefing precedes gameplay. Start presents Resume, Restart Level, Change Level, Options and Quit.

Over a two-second paused sample, the timer remained `89.2666626`, the mission pause byte was 1, and sampled actor state, registered object positions/scalars, shared RNG, clock bytes and result rows were unchanged. The native frame counter advanced from 11158 to 11282. This establishes continued main-loop/frame servicing during a native local simulation pause, not a claim of UDP traffic in an offline game.

Options replaces the visible `IGM` page with `IGMOptions` while preserving the paused world. Circle returns from Options to the pause menu. Circle on the pause menu itself is ignored, even after allowing its animation to finish. Resume clears the native pause byte; the sampled timer then advances from `88.3330536` to `87.2999420`, and a normal Right input moves the human tank. A subsequent native Restart reconstructs the round and restores its 120-second clock. Quit returns to the visible main menu.

Evidence: `local-pause.log`, `options-resume.log`, `A/local-paused-{before,after}.json`, `A/local-options-*.json`, `A/local-resumed-*.json`, `A/local-movement-restored.json`, `A/local-circle-*.json`, `A/local-restart-state.json` and `A/local-quit-ui.json`.

### Ordinary online Battle, two humans and two CPUs

The existing isolated A/B accounts created a PRIVATE ordinary Battle room, used Invite Friends and Accept Invitation, independently confirmed their tanks and entered native gameplay. The disposable UDP relay used no artificial delay/loss during these measurements. Campaign descriptors and its sixteen-slot payload were not used.

| Initiator | Menu on initiator | Menu on other peer | Native pause byte | Observed world |
| --- | --- | --- | --- | --- |
| Owner A | Resume, Restart, Change Level, Options, Quit | None | 0 on both | Both timers and actors advance |
| Guest B | Resume, Options, Quit | None | 0 on both | Both timers and actors advance |

With the owner's menu visible, A's timer advances from `28.6367664` to `26.4524193`, and its frame counter from 5764 to 5895; B also advances. Options continues to advance the world. Resume dismisses only the initiating player's menu. The same behavior is observed with B initiating and resuming, preserving the guest's restricted menu.

A natural round replacement occurs between the two cases, resetting the clock to 120 and the native frame counter. Frame numbers alone cannot identify a pause decision across rounds. These sequential samples establish behavior within each case, not full-world equivalence between asynchronously sampled peers or a whole-round desync proof.

Host Quit recovers both visible main menus. The same unchanged processes then create and join another private Battle room successfully. Evidence: `online-pause.log`, `recreate-room.log`, `A/online-*.json`, `B/online-*.json` and paired window captures. The original relay policy is restored after the baseline.

## Native boundary map

| Operation | Native boundary | Integration consequence |
| --- | --- | --- |
| Start from the local tank update | `0007F5AC`, call return address `000814FC` | Requests presentation through `000BC1C4`; do not treat actor/controller IDs as authenticated room members. Eliminated-player initiation still needs separate coverage. |
| Construct native menu | `000BC1C4` / `000BC1EC`, tail-call `000BB08C` | Retain native owner/guest choices. The existing Campaign interception returns immediately for ordinary Battle. |
| Install or clear menu | `001434B8`, using `scene + 0x9c` | Presentation is distinct from simulation pause. Clearing the root alone must not release a shared barrier. |
| Native menu event/stack handling | Backdrop callback OPD `00AADEF0` resolves to `000BAEE4`; `IGM` and `IGMOptions` remain distinct pages | Observe native Resume and nested Options return; do not interpret temporary page replacement as Resume or invent a Circle-to-resume action. |
| Apply simulation pause | `0001F2E4` then `00033AB0` identifies the round logic; `0002E748` writes its byte at `+0x20` | Reuse native pause behavior and its audio handling. The scene phase-state byte is not the mission pause flag. |
| Battle phase/update and pause selection | `0009FFF8`, including native pause application at return addresses `000A0700` / `000A07C8` | Local UI and online native state choose different pause inputs. A shared adapter must keep the admitted pause asserted when this path runs, without parking the whole phase/UI loop. |
| Main frame counter | `00169238`, state counter at `+0x20` | It checks native frame-state bytes, not the mission pause byte. It continues during observed local pause and resets across round replacement. It is not independently sufficient as an admitted simulation boundary. |
| Frame production / correction | `0016DD64` / `0016EEBC` | These read native frame/queue state, not the mission pause getter. Keep production, reception and UI maintenance outside the simulation pause. |
| Four-slot compact pack / expand | `0016D6D0` / `0016C59C`; compact frame at `+0x2c` | Use the native admitted compact frame for ordering. Preserve stock Battle's four slots and payload; never reuse Campaign's extended tag or metadata implicitly. |
| Room ownership and controls | `active_room_membership()` and Matching2 room notifications | Use authenticated member IDs and roster, not CPU slots or claimed payload senders. |

Native frame advancement and packet production are separate from the mission pause flag in the inspected call paths. Live local pause confirms frame servicing; live online menus confirm continued gameplay/control service but do not create a coordinated frozen online world. Whether an eventual adapter preserves all packet service during a coordinated freeze must be verified again during integration. Resume must therefore use a control lane independent of suspended simulation, rather than depending on gameplay input to reopen it.

## Reuse and selected synchronization approach

Reuse native menu construction/installation, the mission pause setter, existing controller focus policy, Matching2 roster/notification authentication, stock reliable room messages and bounded asynchronous send handling. Factor presentation narrowly if needed; do not reuse `playing_scene()` or Campaign session checks for ordinary Battle.

Campaign's pause request currently requires its descriptor and exactly two members, and its admitted pause serial travels in sixteen-slot compact metadata. Its loading, briefing, result and survivor coordination are also Campaign-specific. Those checks and packet layouts cannot be transplanted to Battle. Preserve them while implementing an independent 2–4-human pause contract.

The planned Battle coordinator serializes requests through the current room owner, binds decisions to a session nonce, round epoch, roster revision and a future native admitted frame, and explicitly rejects or reschedules a missed boundary. A received room message alone never freezes or resumes a world. Every participant must reach and acknowledge the selected boundary; Resume travels over stock reliable room messaging and is released through an agreed continuation boundary. No participant resumes because a local timeout expires. Capability agreement precedes enabling the feature, and unsupported peers cannot enter a partially paused match.

This completes baseline investigation, not implementation or 3/4-player acceptance. Native integration still must prove complete simulation freeze, continued packet/control delivery, bounded queues, input neutrality, timing after Resume, eliminated-player controls, membership changes and round/session teardown.

## Step 2: Coordinator contract

`rpcn/online_pause.h` and `.cpp` implement a pure title-thread coordinator. `online_pause_room.h` projects an authenticated `RoomMembership` snapshot into its participant set, rejecting Campaign descriptors. Member IDs are stored separately from native controller slots; the coordinator holds at most four human IDs and one pending transition. It has no socket, guest-memory access, wall clock or automatic timeout release, and is not connected to live Battle yet.

Every request and decision is scoped by a nonzero 64-bit session nonce and room, a nonzero 32-bit round epoch and roster revision, and the current owner. The transition serial is 64-bit and cannot wrap. Admission frames are monotonically extended within a round, separate from rendering and native service counters. An owner-proposed boundary must be in the future and no more than 600 admitted frames ahead. The native integration must map these boundaries to stock Battle frames without treating counter reset as ordinary progress.

Each authenticated human must advertise protocol version 1. Unknown or incompatible members block activation; capability reports are immutable within their binding. Activation comes from the owner after compatible reports exist on the receiving peer. The owner cannot start or propose pause until every participant acknowledges activation. There is no silent fallback to a mixed shared/local pause match; room messaging and UI enforcement remain the next integration steps.

| State | Admission and release rule |
| --- | --- |
| Running | Any current human can request an explicit pause, scoped to the current serial. The owner serializes one preparation. |
| Preparing pause | Admit only through the proposed boundary. On reaching it, hold admission and report an acknowledgement. Do not admit the next frame while the barrier is pending. |
| Paused | Enter only after the owner's full-participant release decision. Further Start/pause requests cannot toggle Resume. |
| Preparing resume | Keep the world frozen while reaching the common continuation boundary, then park admission there until the full-participant release. |
| Missed boundary | Hold further admission and report the missed frame. Only an authenticated owner decision with a later target and new serial can reschedule it; old acknowledgements/releases are stale. |
| Retired | Reject old requests and decisions. Starting a replacement binding requires explicit retirement rather than an accidental second `begin`. |

Rescheduling a pause preparation permits owner-authorized catch-up to its replacement boundary before committing a stable pause. Rescheduling Resume preserves the already-paused state. The adapter must park admission without parking UI or transport, preserve ordered buffered inputs and prevent paused wall time from becoming simulation catch-up. The contract alone does not establish those native properties.

The native test covers all 2/3/4-participant owner and initiator combinations, a different participant resuming, repeated cycles, sparse member IDs, roster projection, unsupported/unknown capabilities, activation acknowledgements, simultaneous requests, held Start, wrong senders, stale bindings/serials, duplicate release, late preparations, rescheduling, missing acknowledgements and bounded future targets. The test is registered in CTest and standalone-builder CI. Strict-warning compilation, AddressSanitizer/UndefinedBehaviorSanitizer (leak checking disabled under the local sandbox) and the three focused pause/Campaign session/input CTests pass. This is contract acceptance, not live multiplayer feature acceptance.

## Step 3: Reliable control lane and scheduling driver

Matching2 now carries a separate `TBP2` control envelope through stock reliable room messaging. Its version-1 wire image is exactly 64 bytes, with a complete session/room/round/roster/owner binding, transition serial, target frame and authenticated arrival or missed-frame report. Reserved bytes, unused fields, lengths, boolean values and record kinds are checked before delivery. The real notification sender must belong to the current authenticated room roster; only the owner can author activation, preparation and release. Private envelopes are consumed before the native room parser, including malformed or unsupported versions. Ordinary native room messages keep their existing callback path.

The channel has bounded incoming, outgoing and completion storage, coalesces duplicates, permits only one asynchronous send in flight and returns completion failures to the title thread. A stalled send does not block notification polling. A native room replacement, roster/owner change, stop or leave invalidates the channel. Campaign retains its separate protocol. These APIs are dormant until a native Battle adapter opens a channel with an agreed binding; this step does not enable shared pause in live games or establish room capability bootstrap.

`online_pause_driver` runs negotiation, explicit requests, preparations, arrival acknowledgements, missed-boundary rescheduling and releases independently of gameplay production. Its admission result distinguishes normal simulation, ordered frames with frozen simulation and a parked input frame. A pending Resume keeps consuming frozen frames until the agreed boundary, then parks. The owner waits for every participant's arrival and successful submission of its reliable release before releasing its own gate. A failed control send fails closed; neither elapsed time nor repeated polls can resume a participant. The native adapter must present failures and preserve UI/network service while parked.

Tests cover all 2/3/4-player owner/initiator combinations, different resumers, repeated transitions, a lost arrival recovered through the independent control lane, late preparations, reordered activation and release, stalled/failed sends, spoofed senders, obsolete bindings, malformed messages and channel cleanup. Production Matching2 decoding and send futures are exercised by a compiled fixture. Seven focused CTests, 19 Python regression tests (one unavailable `mksquashfs` case skipped), strict-warning compilation, ASan/UBSan with leak checking disabled and the host archive build pass. These results validate the protocol and transport, not complete native simulation freeze or live multiplayer acceptance.

## Step 4: Native Battle admission and simulation freeze

`battle_pause_native.cpp` connects the coordinator to stock Battle without adopting Campaign's extended input layout. A passive versioned `TBPC` marker occupies the title's otherwise empty Matching2 member attribute `0x59`; an existing native payload is preserved. The server-authenticated owner marker supplies a fresh nonce, every human must advertise support, and each native round creates a new binding with its round epoch and canonical roster revision. Campaign descriptors and unmarked rooms remain outside this adapter. Room-level compatibility presentation and Start enforcement are still Step 5 work.

The validated patch gates `00170F30` at `loc_00171208`, before `0015C020` removes compact input. A preparing barrier retains that packet, freezes the native mission and holds `00169238` frame advancement until the coordinator releases it. During a stable pause, ordered stock frames continue through the scheduler while the native mission pause flag freezes gameplay. A narrowly scoped scheduler exception permits this shared pause to consume frozen frames while preserving the title's missing-input wait. Control polling runs from the application update rather than a suspended gameplay producer. A failed send holds mission simulation and frame advancement; it cannot turn into a unilateral Resume.

Paused stock compact frames retain their four slots, tag, frame number, delta and 36-byte payload. Invalid-input bits suppress menu movement/fire; expansion does not enqueue gameplay commands, and obsolete execution commands are retired through the native queue helper. Coordinated Resume reaches a common future admission barrier, then closes any remaining pause presentation and releases simulation. Holding an initiator's native dismissal animation until that release remains Step 5 presentation work. Stable pause keeps native pacing serviced; preparation parks frame advancement without rewriting packet deltas or resetting round counters. The integration does not add a wall-time catch-up path or change keyboard/SDL controller configuration.

The bridge uses native host/guest pause constructors and installation so two-player simulation acceptance can exercise Start and Resume. Full presentation authority, eliminated-player controls, nested Options/dismissal behavior and compatibility messaging remain Step 5. Roster replacement, failure presentation and all teardown/migration cases remain Step 6. Three/four-profile and impaired-network acceptance remain Step 7; the two-profile checks here do not substitute for them.

Step 4 validation: two authenticated profiles completed three clean-relay cycles with A/B/A initiating and the opposite peer resuming. Both peers stopped at identical sampled mission/timer, tank position/scalar, result-row and shared-RNG states; each stayed unchanged during two-second holds while native service frames advanced. Movement recovered after every Resume, and the observed timer drops matched active play rather than the paused wall interval. The final integration run stopped at `112.408585`, `107.690628` and `104.373253` seconds; both settled native menus were also captured. Private executable identity and snapshots are under `analysis/battle-shared-pause/step1/step4-*`; the original local relay impairment policy is restored.

The native fixture checks packet preservation, parked counter/mission holds, frozen-frame queue retirement, exact-once presentation, common release, 32-bit frame wrap, counter regression, send failure, room loss during polling and local/Campaign exclusion. Patcher tests check exact anchors, atomic rejection and idempotence; the complete configured patch pipeline and native executable build pass. Seven focused CTests, targeted Python regressions, ASan/UBSan with local leak checking disabled, and packaged-only compilation of the new adapter with diagnostics disabled pass. One packaging test requiring unavailable `mksquashfs` is skipped. Diagnostic logging is used only for private observations; shared pause requires no diagnostic runtime option and production builder defaults remain OFF. This completes the native integration step, not the remaining menu/lifecycle or 3/4-profile acceptance steps.

## Step 5 progress: responsiveness and frame pacing

Resume activation now requests the shared release before native code starts closing the initiator's menu. The admission lead is six frames; guest requests include their observed frame so the owner does not propose a boundary already behind that requester. Completed transitions stop retransmitting obsolete application controls. Only the current shared Battle pause backdrop receives three times the animation delta; the menu manager retains the original delta for its other work. Local Battle and Campaign do not use this animation adjustment. A native input hook reads the normal Start edge independently of a surviving tank, without changing keyboard or SDL controller configuration.

Four alternating two-profile pause/resume cycles passed on the rebuilt executable. Pause samples had identical mission timers on both peers. Observed button-to-both-menu transitions ranged from 0.552 to 1.155 seconds, including probe polling and native network waits; faster animation does not eliminate reliable room-message latency. The fixture and three pure pause CTests pass, along with packaged production-policy checks. This is partial Step 5 evidence; nested Options, round-changing actions and full 3/4-profile acceptance remain outstanding.

The reported invitee FPS drop was investigated separately from simulation slowdown. The private relay was still injecting asymmetric delay, packet loss, duplication and reordering. A capture showed the invitee at 52 FPS under that policy. After removing synthetic impairment, both overlays showed 58 FPS, and both showed 60 FPS after four cycles on the rebuilt executable. A subsequent five-second read-only sample measured 59.67 native frames/second on the host and 59.58 on the invitee, with mission timers advancing at 0.992 and 0.993 seconds per wall second respectively. These observations do not establish performance on every connection or resolve impaired-network acceptance. Interactive test windows are left on a clean relay; the original impairment policy is saved privately for explicit fault tests.
