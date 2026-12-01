# RPCN relay extension version 1

Status: the local development server and player implement negotiated allocations and forced UDP relay gameplay, including a completed three-player public match. The WSS backend and player pass native TLS fixtures; automatic route selection is undergoing Step 10 gameplay and recovery validation. Production has not been deployed. Server base: `leomoon/rpcn` commit `7a3c3c480d54d7b51a7a231655c778821097ee4e`. Client baseline: `59ceae5`. Check these pins when integrating; the specification does not enable the transport.

## Compatibility and discovery

Keep the ordinary RPCN server-info packet and protocol version 34 unchanged for existing clients, including RPCS3 and other PS3 games. Relay-aware clients offer TLS ALPN `rpcn-relay/1`. The server selects it only when relay is enabled. No selection means stock protocol 34 and no extension commands. A server that does not implement ALPN must still accept the ordinary connection. Do not send experimental commands to identify a server.

Only after ALPN selection, the server-info packet body is `u32(34), "RLY1", u16(1), u16(flags)`. Flags: bit 0 UDP relay, bit 1 WSS relay; at least one must be set and unknown bits are rejected in version 1. The normal RPCN outer packet header is unchanged. Never accept an extended greeting without the matching ALPN selection, or a stock greeting after selecting the extension. Clear capabilities on every connection change. ALPN is protocol selection, not authentication; endpoint/ticket/key operations require a successful RPCN login.

The current client uses libcurl connect-only TLS. Its SSL-context hook and OpenSSL ALPN APIs must be exercised against a TLS fixture before this negotiation is wired into production. Do not globally replace HTTP ALPN settings in unrelated curl requests. The stock client path continues to use its current trust policy.

## Primitive encoding

All integers are unsigned little-endian, strings are `u16(byte length)` followed by UTF-8 with no NUL terminator. Strings have field-specific limits. Every message must consume exactly its declared bytes; reject trailing bytes, integer overflow, unknown enum values, invalid UTF-8 and fields exceeding limits before allocation. No native structs are serialized. The fixtures use ASCII endpoint names so both implementations can validate the same conservative endpoint subset.

Allocation ID and epoch are independent random 16-byte values. Communication ID is exactly twelve bytes (including the `_00` suffix) as in the current RPCN room commands. Room ID, login generation and route generation are u64. Member identity is `u16(member ID), u64(membership generation)`. Membership generations are server-issued, not client claims. Sequence numbers are u64 and monotonically increase per key across packet types.

## Control operations

Reserve request IDs 0x7000 allocate, 0x7001 refresh, 0x7002 release and 0x7003 route select. Reserve notification IDs 0x7000 peer ready, 0x7001 route acknowledgment and 0x7002 revoked and 0x7003 peer departed in the separate notification namespace. They do not overlap the current stock/admin commands. Return one explicit u8 result before each reply payload: 0 success, 1 unauthorized, 2 expired, 3 unavailable, 4 invalid, 5 capacity. Failed replies contain no success payload. Never renumber existing commands.

| Message | Body after outer RPCN framing (and result byte for replies) |
| --- | --- |
| Allocate request | communication ID, room ID; derive account/login/member from authenticated session |
| Allocate reply | allocation ID, epoch, login generation, own member identity, u32 lifetime seconds, u32 maximum guest datagram, u16 maximum UDP payload, u16 flags, endpoint record, 32-byte client-to-server key, 32-byte server-to-client key, 4-byte nonce prefix per direction, u16-sized WSS ticket (maximum 512 bytes) |
| Refresh request | allocation ID, epoch; server validates current session/membership |
| Refresh reply | u32 lifetime seconds, replacement WSS ticket; fresh single-use ticket invalidates unused predecessors |
| Release request | allocation ID, epoch |
| Release reply | empty success payload; repeated release by the same session is idempotent |
| Route select request | allocation ID, epoch, target member identity, route generation, u8 route (1 direct, 2 relay); allocation transport binding determines UDP/WSS |
| Route select reply | target member identity, route generation; receipt alone does not activate the guest |
| Peer ready notification | own allocation ID, epoch, peer member identity, u64 route generation, u16-sized peer NPID (maximum 16 bytes); both peers authorized; identity discovery is independent of relay binding, while relay route selection requires both bindings |
| Route acknowledgment notification | recipient allocation ID and epoch, peer member identity, route generation, selected route; route 0 requests renegotiation, and routes 1/2 commit only after matching selections by both members |
| Peer departed notification | recipient allocation ID, epoch, departed member identity; discard its routing/queued data and require a fresh handshake for a replacement generation |
| Revoked notification | allocation ID, epoch, u8 reason (1 leave, 2 logout, 3 expiry, 4 room closed, 5 removed, 6 shutdown) |

The initial route generation is 1; the automatic route-selection implementation must advance it per pair before proposing a replacement route. Conflicting selections are rejected and cause a fresh proposal, never unilateral activation. Control messages and revoked notifications cannot substitute for the genuine peer challenge/ack exchange. Allocations authorize only the exact title/room/member generation. Keys and tickets never appear in logs or client config files.

## Endpoint record

An endpoint record is `u16(flags), string(UDP host), u16(UDP port), string(WSS URL)`. Maximum UDP host 253 bytes; maximum URL 2048 bytes. For disabled transports the corresponding string and port are empty/zero. Enabled UDP requires a nonzero port and a DNS name or numeric IP without scheme, whitespace, slash or wildcard bind address. WSS requires a full `wss://` URL with explicit path, optional port, no userinfo, fragment, query or control characters. A deployment may use any valid hostname/path/port. IPv6 URL literals require brackets. No endpoint defaults are inferred from the login address. The URI library performs final DNS/IP/IDNA parsing before connection; malformed literals fail before issuing a ticket.

Separate server fields are `relay_udp_bind`, `relay_udp_public_host`, `relay_udp_public_port`, `relay_ws_bind`, `relay_ws_path`, `relay_wss_public_url`. Validate enabled endpoints at startup and validate the received record again in the client. Local bind addresses are never advertised. WSS normally terminates at nginx and reaches the loopback WS backend. The public client requires TLS and checks hostname/certificate with its existing server trust policy; a configured private CA permits certificate validation, never disables it. Reject redirects. Send an audience-bound ticket only after TLS validation and upgrade, never send account passwords to a relay endpoint. Different authenticated servers have separate endpoint and ticket state.

## UDP envelope

Envelope: `"RLY1", u8(version=1), u8(type), u16(ciphertext length), allocation ID, epoch, u64(sequence), target member identity`, then ciphertext and a 16-byte ChaCha20-Poly1305 tag. Authenticate the entire header as associated data. Types: 1 bind, 2 bind acknowledgment, 3 data, 4 ping, 5 pong, 6 challenge, 7 challenge response, 8 close. Fixed header size is 58 bytes; outer payload maximum starts at 1200 bytes, leaving 1126 bytes for encrypted content. DATA plaintext starts with an authenticated u64 route generation, leaving 1118 bytes for the guest datagram. Nonce is the direction's four-byte prefix followed by the sequence encoded little-endian. Replacing allocation keys is mandatory before counter reuse/exhaustion. A replay window permits bounded reordering. The server re-encrypts under the destination allocation key and puts the authenticated original sender member identity in the target/sender slot on downstream packets.

Bind/challenge bodies contain a random 16-byte challenge. Echoes prove return reachability before forwarding. Control target identity is zero; data targets a current room member. Never update a source endpoint before authentication and challenge validation. Fragmentation is not defined yet: reject guest packets exceeding the negotiated UDP limit until Step 7 measures and specifies bounded reassembly, or select WSS once implemented. Never silently truncate a guest datagram.

## WebSocket messages and tickets

Subprotocol `rpcn-relay.v1`. Disable compression initially. First binary message is `"RLA1", u16(ticket length), ticket`. A successful bounded binary acknowledgment is `"RLA1", u8(0)`; failures close without gameplay. Tickets bind allocation/epoch, login generation, relay audience and expiry; consumption is atomic and single-use. Reconnect requires a fresh ticket from authenticated RPCN control. Start with a five-second authentication deadline, independent connection caps and message-size limits.

Gameplay message is `"RLD1", sender member identity, target member identity, u64(route generation), u32(payload length), payload`. Preserve one datagram per complete binary message; enforce negotiated maximum before buffering fragmented messages. Use library masking/framing/control handling. Server validates sender from the authenticated binding, not the body alone. Both upstream and downstream follow the same shape. Ping/pong is WebSocket control traffic. No text gameplay messages. TCP head-of-line blocking remains; bound queued bytes and age and prefer UDP.

## Dependency and platform decisions

Use the already pinned OpenSSL 3.6.5 EVP ChaCha20-Poly1305 and RAND APIs explicitly on the C++ side, and the fork's existing `openssl` crate on the Rust side. Verify AEAD nonce/tag sizes with known-answer fixtures; never call crypto through a private libcurl backend symbol. OpenSSL is Apache-2.0. Preserve the Cargo.lock-resolved crate version until the implementation requires a reviewed update.

Use the existing pinned libcurl 8.23.0 WebSocket connect-only APIs on the player, enabling HTTP, HTTPS, WS and WSS in dependency builds. libcurl is curl-licensed. This requires building the same pinned libcurl/OpenSSL pair on macOS instead of assuming Apple's system curl exports WebSocket APIs. Extend macOS bundling and system-trust handling accordingly; do not ship a runtime that compiles against new headers but resolves old system symbols. The server uses Tokio Tungstenite 0.30.0 (MIT) with handshake support and no TLS backend; Cargo.lock pins its dependency graph. Public TLS terminates at nginx. Neither dependency choice permits handwritten WebSocket framing in production.

Local protocol contract command: `python3 scripts/test_relay_contract.py`. Dependency probe command: `python3 scripts/test_relay_contract.py --dependencies`. Native or cross-compiled Windows/macOS probes must use the pinned libraries and compilers; a host Linux compile cannot establish those results. Native Linux probes are exercised in Step 1; Windows/macOS packaged-library verification is required in Step 13 after the macOS dependency build changes. No native Windows/macOS result is claimed by the Linux probe. Later CI integration must run the probes against the packaged libraries, not just development packages.

## Implemented WebSocket backend limits

The loopback backend requires the configured exact path and `rpcn-relay.v1` subprotocol. Upgrade and the first authentication message share a five-second deadline. There are at most 128 open sessions and 32 unauthenticated sessions. Allocation tickets are 32 random bytes, expire after 30 seconds, and bind to the configured public WSS audience and the live allocation/login/member generation. Refresh replaces an unused ticket; successful authentication consumes it atomically. Connection replacement increments a binding generation, and stale UDP packets, queued datagrams and old disconnect callbacks cannot affect the replacement.

Binary messages are capped at 65,543 bytes including the 36-byte envelope; the library bounds fragmented reassembly and handles masking, control frames and partial writes. Compression is not negotiated. Each WebSocket has a 16-datagram outbound queue, with one-second maximum queue age and a two-second write deadline. The UDP forwarding queue holds at most 256 datagrams, each at most 1,126 payload bytes. Oversized WebSocket-to-UDP datagrams close the sending stream instead of truncating data. Per-account, room and global gameplay budgets are shared across transports. WebSocket pings run every five seconds, with a matching-pong deadline of 15 seconds.

Step 8 verifies the server backend using isolated sockets. Secure player WSS connections and automatic per-pair route agreement remain later steps.

## Player WebSocket transport

`TB_RPCN_RELAY=wss` forces the developer WSS route. The worker prepares WSS after one second without a usable UDP relay binding, unless forced UDP was selected. curl's multi API pumps DNS, TCP, TLS and HTTP Upgrade independently of RPCN login. The client requires WSS, certificate and hostname validation, the selected server's CA policy, the exact versioned subprotocol and no redirects or compression. Tickets are sent only after successful TLS and Upgrade validation.

The player bounds fragment reassembly to 65,543 bytes, preserves empty datagrams, handles interleaved ping/pong frames and uses a 16-message queue with a one-second age limit. A disconnected stream requests a fresh allocation ticket before reconnecting, with at most two reconnect attempts per allocation. Room, login and server changes cancel the transport and guest queue. The shared per-pair logical address remains the source returned to the guest. Automatic direct-versus-relay route agreement is still Step 10.

Linux native fixtures validate the player against both a TLS fault fixture and the actual Rust backend behind a TLS proxy. The macOS dependency recipe now includes pinned curl/OpenSSL, with system certificate trust preserved. Windows/macOS packaged fixture execution remains a required Step 13 check; Linux execution does not establish those platform results.

## Route agreement and recovery

Direct and relay candidates use independent bidirectional peer handshakes. The player prefers a verified direct path and gives it a 1.5-second head start before proposing a ready relay path. Both members must select the same route and generation over authenticated RPCN control before gameplay uses it. Route acknowledgments include the recipient allocation epoch. Conflicts trigger a new generation, and repeated proposals recover dropped notifications. Candidate handshake packets use generation zero; gameplay requires the committed generation.

The guest keeps the same logical address across route changes. Direct packets are translated at the adapter boundary, and relay datagrams retain their authenticated member identity. Each peer has an eight-second initial setup deadline. Retired route packets and queued data fail generation checks. An immediate direct send failure starts recovery and admits traffic to a bounded queue, with a one-second maximum age, while a replacement route is agreed. It does not expose the first native send error as a completed peer disconnection. Unrecoverable transport or allocation failure clears the queue and identity.

Local multi-process fixtures bind distinct loopback addresses through the developer-only `TB_RPCN_PEER_BIND_IP` setting. Each can then use port 3658, matching stock RPCN's same-NAT port assumption. `TB_TEST_BLOCK_DIRECT_FILE` belongs only to the test preload driver and can interrupt direct sends without changing host networking. These fixtures do not establish real cross-network NAT compatibility; that remains a Step 14 check.
