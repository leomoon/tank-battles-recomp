# Relay timing diagnostics

Relay transport and title timing must be measured separately. A connected allocation, a successful asynchronous send or the spinning-star indicator does not establish the rendered frame rate. RPCN login/server ping is not the peer-to-peer round-trip time.

## Capture controls

Set `TB_PACING_TRACE`, `TB_PACING_TRIGGER`, `TB_PACING_ROLE=host|invited` and `TB_PACING_SECONDS` before launching. Touch the trigger during actual gameplay. `TB_PACING_REPEAT=1` permits another bounded capture in the same process, replacing the previous file; copy completed files before triggering again. `TB_PACING_FRAME_ONLY=1` removes high-volume identity observations and socket-call events while preserving pacing, interval and update events. Check the report's dropped count and completeness before drawing timeline conclusions.

Event 23 records the original receive-path interval selection at `0x00171264`: the parsed message's interval, the original lower bound and the selected stored target, all in seconds. Its legacy JSON operand names contain `us`, but `received_interval_provenance` in `scripts/pacing_report.py` gives explicit seconds. This hook changes no guest registers or memory. It distinguishes a slow received value from a locally selected minimum; it does not by itself explain how the sender produced that value.

`TB_FRAME_BUDGET`, `TB_FRAME_BUDGET_TRIGGER`, `TB_FRAME_BUDGET_DELAY=0` and `TB_FRAME_BUDGET_SECONDS` arm the existing frame-budget recorder. Correlate its clock mapping from the startup log using `scripts/pacing_report.py --frame-budget ... --startup-log ...`. Main-update calls, completed presentation intervals and simulation delta have different meanings. Recovery may produce more update calls than displayed frames. Never add network-thread receive waits to main-thread render time.

`TB_RELAY_METRICS=1` enables five-second aggregates for outgoing queue residence, decoded queue residence, queue rejection and expiration. Disabled diagnostics do not create files. `TB_RELAY_PACKET_TRACE=/absolute/path` records at most 65,536 metadata rows containing local monotonic timestamp, stage, length and a non-cryptographic payload fingerprint, never payload bytes or keys. Stages 0/1 are outgoing enqueue/successful transport send; 2/3 are decoded enqueue/guest consumption. The final partial 128-row batch may remain buffered until process exit. Fingerprints are correlation aids, not authentication or proof of loss; controls are consumed before the guest queue and therefore have no stage 2/3 counterpart.

`scripts/relay_packet_report.py A.trace B.trace --same-host` matches fingerprints in time order, consuming each match once and bounding matches to two seconds. Its one-way durations are valid only when both test processes share the same host monotonic clock. Different machines need local-duration measurements or a proper echo protocol. Startup, shutdown and unmatched controls must not be labeled packet loss.

On Linux, the test-only preload in `tests/rpcn/relay/network_path.c` uses `TB_TEST_NETWORK_DEVICE` to bind external IPv4 sockets to one interface while leaving loopback wake sockets alone. It changes no system routing or production transport behavior and fails socket operations when device binding fails. Verify public IPs and live socket interface bindings before accepting the topology. Both test windows must remain ungrouped, with physical controller input limited to the focused fixture window.

## Server measurements

RPCN revision `3a3e22e` adds optional `relay_metrics=true`, default false. It logs bounded five-second UDP receive-to-forward processing/send durations, oversize/global-budget denials, send errors and no-output counts. No-output includes both handled controls and rejected packets and must not be interpreted as gameplay loss. WSS logs queue-to-completed-send age for successfully forwarded messages. Authentication, authorization, replay and rate limits remain unchanged.

Deploy through the existing Ansible RPCN role. Ansible commit `0be0d2a` pins the diagnostic server and enables its counters on lmoc2. Review logs after the operator deploys; preparation does not establish production measurements. The existing HTTPS proxy, certificate renewal and account database require no changes.

## Public two-network baseline, 2026-12-01

The same Linux host ran RelayDiagA over Ethernet and RelayDiagB over mobile-hotspot Wi-Fi. Public socket inspection confirmed `192.168.50.30%enp12s0` and `10.241.197.86%wlp10s0` connected to `193.122.182.151:3659`, with distinct home/mobile public IPs and forced UDP relay. Public account signup succeeded through each path. The user observed a persistent network-wait indicator on red player B; both peers completed matching round results.

The initial 20-second pacing buffers overflowed and cannot support complete timeline claims. Independent frame-budget files counted 1,124 host and 1,139 invitee presentation events over approximately 19.98 seconds, roughly 56.2 and 56.9 FPS. The later paired ten-second capture was complete with zero dropped pacing events on either peer: 59.39 host and 61.90 invitee main updates/second. The received interval median was approximately 15.7 ms; the original 16.667 ms minimum commonly won the comparison. This baseline reproduces the wait indicator but not the previously reported sustained 30 FPS. It is not a performance fix.

Matched packets within that lossless window took median 90.63 ms from A's successful relay send to B's decoded enqueue and 80.73 ms in the reverse direction, with p95 approximately 100.7 ms both ways. Outgoing local queue residence averaged 5.15/5.52 ms and was bounded near 10.1 ms. Decoded residence averaged 0.016/0.022 ms. These combined external-path measurements include network travel, server work and receive-worker scheduling; they do not independently identify server cost. The earlier 20-second invited-Linux capture with a Windows host instead recorded 31.63 updates/second and median requested interval 33.36 ms, which remains a distinct unresolved case.

The next comparison must reproduce the slow update rate under controlled conditions, exchange host roles and measure how the host's communicated interval changes. Test a transport scheduling correction only against equal packet conditions and preserve frame progression, session state and original arithmetic. Do not declare success solely because the counter shows 60 or the two Linux peers stay connected.

## Controlled-delay candidate scope

The operator deployed the diagnostic server. Public UDP forwarding samples measured approximately 70–104 microseconds mean and maxima below 0.5 ms, with no global-budget denials or send errors in those samples. The current user-visible symptom was clarified as movement pauses/jumps at mostly 60 FPS, with occasional dips to approximately 54 or 47. This must not be conflated with the older sustained 30 FPS sample.

The controlled mobile-side proxy applies delay in both directions. A configured 30 ms therefore adds roughly 30 ms to each peer-to-peer direction and 60 ms to an echo round trip, not 30 ms to the entire round trip. Zero-delay, fixed-delay and variable-delay captures kept the received target mostly at 16.667 ms, while the invitee ran additional catch-up updates. With variable delay, the original one-frame helper rejected many skipped presentation decisions when the observed backlog exceeded one frame.

`TB_ONLINE_PACING=catchup-render` is an opt-in comparison candidate, not the release default. It considers a fresh backlog of at most six frames but grants eligibility only after the ORIGINAL title advances exactly one local frame and performs its ordinary update. It tracks the local displayed frame, never refreshes snapshot age from duplicates, rejects stale state and later/jumped advances, and changes only the existing render-skip decision. Simulation, requested intervals, peer clocks and transport validation are untouched. It requires measured presentation/visual and synchronization acceptance before promotion.

## Step 14 paired comparison

`scripts/relay_delay_proxy.py` is a bounded opaque test proxy with live per-direction delay/jitter/loss controls. `scripts/relay_network_gameplay.py` launches synthetic players on distinct interfaces and keeps windows ungrouped. `scripts/relay_capture_phase.py` stores phase conditions and resets artificial conditions on normal completion or SIGTERM. It rejects captures without numeric game-frame headers. `scripts/relay_cadence_report.py` counts completed guest-frame serials independently of update calls and window refreshes, and reports sliding one-second minima and frame gaps. A dropped pacing event marks its event counts as lower bounds; independent presentation timestamps are not silently discarded or treated as a complete pacing timeline.

The ten-second phases used 40 ms mean additional mobile-proxy delay with uniform ±40 ms jitter, no intentional loss, and five-second settling. Fixed 30 ms delay and zero-added-delay phases were measured separately. The public mobile network remains uncontrolled, and CPU action differs between rounds, so these are bounded comparisons rather than an exact frame-by-frame replay. No original-PS3 claim is made.

| Host assignment | Original invited FPS, two jitter phases | Candidate invited FPS, two jitter phases |
| --- | --- | --- |
| Ethernet A hosts, mobile B invited | 55.9, 56.4 | 58.3, 59.0 |
| Mobile B hosts, Ethernet A invited | 55.1, 54.2 | 57.7, 56.2 |

In the A-host jitter comparison, original invited p95 completed-frame gaps were 33.33/33.12 ms versus candidate 16.88/17.12 ms. Host rates remained approximately 59 FPS in those phases. With roles reversed, the second candidate sample also had a shared slowdown (host 56.5, invited 56.2), so it must not be characterized as an isolated invitee failure. Fixed-delay and zero-delay phases were generally near 59–60 FPS. Separate 1% packet-loss phases completed with bounded behavior in the reversed assignment. Evidence is under `analysis/rpcn-relay/dual-network/{A,B}/{original-cadence,candidate-cadence,original-swapped,candidate-swapped}`.

The original one-frame helper rejects fresh catch-up requests with gaps greater than one even when the original game advances and updates a frame. The opt-in candidate grants additional conservative render eligibility under a bounded fresh backlog and measurably improves jitter-induced presentation gaps. It remains experimental until Step 15 acceptance. The user confirmed less lag but still observed the network indicator and dips around 50 FPS. Shared manual dips also occurred with both peers' requested interval rising to approximately 19–20 ms. The old sustained 30 FPS sample and persistent movement/input latency remain distinct unresolved evidence; neither is declared fixed by this comparison.
