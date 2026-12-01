# Local forced UDP relay gameplay

These Linux fixtures use a new local RPCN database and synthetic `RelayA` through `RelayD` accounts. They never connect to the production server. They prove gameplay forwarding with direct peer sends rejected on one machine; they do not reproduce a carrier NAT or replace a test on independent networks.

Build the server and native player first. Prepare a new, empty fixture directory and run the fixture under a persistent user service, so a terminal or automation timeout cannot terminate RPCN during a round:

```sh
systemd-run --user --unit=rpcn-relay-local --collect \
  --working-directory="$PWD" \
  python3 "$PWD/scripts/relay_local_fixture.py" \
  --root "$PWD/analysis/rpcn-relay/new-local"
```

Wait for `analysis/rpcn-relay/new-local/ready`. The fixture generates a local certificate, selects available TCP login and UDP relay ports on `127.0.0.2`, creates four accounts and establishes mutual friendship between A and B. RPCN discovery uses `127.0.0.2:3657`, so only one fixture can own that discovery endpoint at a time. To reuse an existing fixture database, run `server/target/debug/rpcn` with that fixture directory as its working directory instead of rerunning account preparation.

```sh
python3 scripts/relay_local_gameplay.py launch \
  --fixture analysis/rpcn-relay/new-local --players AB
```

The helper launches only its own `rpcn-relay-test-a` and `rpcn-relay-test-b` user services. On Hyprland it removes those windows from groups without changing desktop configuration or other windows. Both players use `TB_RPCN_RELAY=udp`. A fixture-only preloaded adapter rejects direct IPv4 peer `sendto` calls while allowing RPCN discovery; relay traffic and queue wakeups use separate connected sockets. This is a deliberate direct-path blocker, not a router/NAT simulation.

Physical keyboard and controller input operates the focused fixture window. Background fixture windows remain neutral, preventing one controller from selecting different result-menu actions on both peers. Programmatic input targets the specified player independently and does not require changing window focus. These input rules apply only to the test adapter, not the distributed game.

```sh
python3 scripts/relay_local_gameplay.py tap \
  --fixture analysis/rpcn-relay/new-local --players A --keys down,select
python3 scripts/relay_local_gameplay.py status \
  --fixture analysis/rpcn-relay/new-local --players AB
python3 scripts/relay_local_gameplay.py stop \
  --fixture analysis/rpcn-relay/new-local --players AB
```

Supported taps are `up`, `down`, `left`, `right`, `select`, `back`, `start` and `refresh`. Allow room creation and loading transitions to finish before sending the next menu action. Each player's session logs live under the fixture's `logs-A` or `logs-B` directory. Route counters report successful outgoing guest bytes, received guest bytes, the largest guest datagram and rejected oversized sends. A bound allocation or a successful login alone is not evidence of gameplay: verify genuine peer handshake completion, increasing counters on both players, matching gameplay/results and the next-map transition.

Stop the fixture server after the players when testing is finished:

```sh
systemctl --user stop rpcn-relay-local
```

The native socket/handshake/TLS/queue suite is available through `ctest --test-dir /tmp/rpcn-relay-checks --output-on-failure` after configuring and building `tests/rpcn` there. `python3 scripts/test_relay_input.py` separately verifies focused physical controls and targeted background injection without requiring a physical controller.

## Mixed routes and recovery

The gameplay helper accepts `--routes A=auto,B=udp,C=auto` for a three-player public room. It binds the peer sockets to separate loopback addresses, permits ordinary direct UDP for automatic peers and keeps forced peers behind the test direct-traffic blocker. All windows remain ungrouped and physical controller input stays confined to the focused fixture window.

Creating `A.block-direct` inside the fixture directory blocks A's direct sends while its connected relay socket keeps working. Remove that file to restore direct sends. Use this only during controlled testing: the current gameplay must recover through a new route generation, retain its logical peer address and avoid a disconnection callback. The native `relay_route_runtime` fixture covers immediate send failure and stale packets; `relay_remote_recovery` covers a remote generation change after an established session has exceeded the initial setup deadline.

Restarting the fixture server deliberately disconnects the RPCN control sessions. Announce this before doing it and never classify a simultaneous menu or map-transition failure as independent evidence. No network fault injection should run while the user is manually checking rematches or level changes.
