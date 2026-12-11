#pragma once
#include <array>
#include <cstdint>
#include <span>
namespace tb::rpcn::campaign {
// Streaming SHA-256 for cross-platform content comparison, not authentication.
class ContentHash {
    std::array<uint32_t,8> state_{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::array<uint8_t,64> buffer_{};
    uint64_t bytes_=0;
    unsigned used_=0;
    void block();
public:
    void update(std::span<const uint8_t>);
    std::array<uint8_t,32> finish()const;
};
}
