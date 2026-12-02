#pragma once
#include "peer_udp.h"
#include "relay_wire.h"
#include <chrono>
#include <memory>
#include <optional>
namespace tb::rpcn::relay {
struct Datagram {
    Member sender;
    Bytes payload;
    std::chrono::steady_clock::time_point created = std::chrono::steady_clock::now();
    uint64_t route_generation = 1;
};
// Owned and pumped by one worker. This socket is never handed to sysNet.
class UdpBinding {
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    explicit UdpBinding(Allocation);
    ~UdpBinding();
    UdpBinding(const UdpBinding &) = delete;
    bool ready() const;
    // The socket incoming datagrams arrive on, or -1 before resolution, for event waits.
    int64_t wait_socket() const;
    bool send(Member, std::span<const unsigned char>, uint64_t route_generation = 1);
    std::vector<Datagram> pump();
};
class WssBinding {
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    WssBinding(Allocation, std::string ca);
    ~WssBinding();
    WssBinding(const WssBinding &) = delete;
    bool ready() const;
    int64_t wait_socket() const;
    bool send(Member, std::span<const unsigned char>, uint64_t route_generation = 1);
    std::vector<Datagram> pump();
};
} // namespace tb::rpcn::relay
namespace tb::rpcn {
struct RelayRouteInfo {
    PeerAddress logical{};
    uint8_t route = 0;
    uint32_t latency = 0;
};
using RelayDirectSender = int32_t (*)(const void *, uint32_t, PeerAddress, uint64_t);
#ifdef TB_RPCN_RELAY_OPENSSL
bool relay_forced();
bool relay_enabled();
void relay_route_ack(std::span<const unsigned char>);
void relay_begin_peer(const std::string &);
void relay_suspend_peer(const std::string &);
void relay_candidate(const std::string &, PeerAddress, bool, uint32_t);
RelayRouteInfo relay_route_info(const std::string &);
void relay_set_direct_sender(RelayDirectSender);
bool relay_direct_current(PeerAddress, uint64_t);
void relay_ingest(PeerAddress, std::span<const unsigned char>);
void relay_peer_ready(std::span<const unsigned char>);
void relay_peer_gone(std::span<const unsigned char>);
std::vector<std::string> relay_take_departed();
std::optional<PeerAddress> relay_peer_address(const std::string &);
std::optional<PeerAddress> relay_local_address();
struct RelayControl {
    PeerAddress source;
    relay::Bytes payload;
};
std::vector<RelayControl> relay_take_controls();
void relay_enter_room(std::span<const unsigned char> title, uint64_t room);
void relay_leave_room(uint64_t room);
void relay_reset();
int32_t relay_send(const void *, uint32_t, PeerAddress);
std::optional<PeerAddress> relay_install_peer(std::string, relay::Member);
void relay_revoked(std::span<const unsigned char> body);
#else
inline bool relay_enabled() { return false; }
inline void relay_route_ack(std::span<const unsigned char>) {}
inline void relay_begin_peer(const std::string &) {}
inline void relay_suspend_peer(const std::string &) {}
inline void relay_candidate(const std::string &, PeerAddress, bool, uint32_t) {}
inline RelayRouteInfo relay_route_info(const std::string &) { return {}; }
inline void relay_set_direct_sender(RelayDirectSender) {}
inline bool relay_direct_current(PeerAddress, uint64_t) { return false; }
inline void relay_ingest(PeerAddress, std::span<const unsigned char>) {}
inline bool relay_forced() { return false; }
inline void relay_peer_ready(std::span<const unsigned char>) {}
inline void relay_peer_gone(std::span<const unsigned char>) {}
inline std::vector<std::string> relay_take_departed() { return {}; }
inline std::optional<PeerAddress> relay_peer_address(const std::string &) { return {}; }
inline std::optional<PeerAddress> relay_local_address() { return {}; }
struct RelayControl {
    PeerAddress source;
    relay::Bytes payload;
};
inline std::vector<RelayControl> relay_take_controls() { return {}; }
inline void relay_enter_room(std::span<const unsigned char>, uint64_t) {}
inline void relay_leave_room(uint64_t) {}
inline void relay_reset() {}
inline int32_t relay_send(const void *, uint32_t, PeerAddress a) {
    return a.ip[0] == 198 && (a.ip[1] == 18 || a.ip[1] == 19) ? -3 : -1;
}
inline std::optional<PeerAddress> relay_install_peer(std::string, relay::Member) { return {}; }
inline void relay_revoked(std::span<const unsigned char>) {}
#endif
} // namespace tb::rpcn
