#pragma once
#include "peer_udp.h"
#include <cstddef>
#include <optional>
#include <span>
namespace tb::rpcn {
// Decoded datagrams only. Producers never write guest memory.
uint64_t peer_queue_generation();
bool peer_queue_push(PeerAddress, std::span<const unsigned char>, uint64_t generation = UINT64_MAX);
int32_t peer_queue_receive(void *, uint32_t, bool peek, PeerAddress &,
                           std::optional<PeerAddress> connected = {});
int64_t peer_queue_wake_socket();
void peer_queue_clear();
void peer_queue_discard(PeerAddress);
} // namespace tb::rpcn
