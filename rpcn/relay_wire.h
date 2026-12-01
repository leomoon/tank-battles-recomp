#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
namespace tb::rpcn::relay {
using Bytes = std::vector<unsigned char>;
using Id = std::array<unsigned char, 16>;
struct Member {
    uint16_t id = 0;
    uint64_t generation = 0;
    bool operator==(const Member &) const = default;
};
struct Endpoints {
    uint16_t flags = 0, udp_port = 0;
    std::string udp_host, wss_url;
};
struct Allocation {
    Id id{}, epoch{};
    uint64_t login = 0;
    Member member;
    uint32_t lifetime = 0, max_guest = 0;
    uint16_t max_udp = 0;
    Endpoints endpoints;
    std::array<unsigned char, 32> up{}, down{};
    std::array<unsigned char, 4> up_prefix{}, down_prefix{};
    Bytes ticket;
};
struct Ready {
    Id allocation{}, epoch{};
    Member peer;
    uint64_t route_generation = 0;
    std::string npid;
};
Ready peer_ready(std::span<const unsigned char>);
struct Frame {
    unsigned char kind = 0;
    uint64_t seq = 0;
    Member member;
    Bytes payload;
    uint64_t route_generation = 1;
};
uint16_t greeting(std::span<const unsigned char>, bool negotiated);
Endpoints endpoints(std::span<const unsigned char>);
Allocation allocation(std::span<const unsigned char>);
Bytes seal(const Allocation &, bool upstream, const Frame &);
Frame open(const Allocation &, bool upstream, std::span<const unsigned char>);
Bytes allocation_identity(const Allocation &);
class ReplayWindow {
    uint64_t highest_ = 0, low_ = 0, high_ = 0;

  public:
    bool accept(uint64_t);
};
} // namespace tb::rpcn::relay
