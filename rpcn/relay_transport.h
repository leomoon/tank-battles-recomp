#pragma once
#include "relay_wire.h"
#include <chrono>
#include <memory>
#include <optional>
namespace tb::rpcn::relay {
struct Datagram {Member sender;Bytes payload;};
// Owned and pumped by one worker. This socket is never handed to sysNet.
class UdpBinding {
 struct Impl;std::unique_ptr<Impl> impl_;
public:
 explicit UdpBinding(Allocation);
 ~UdpBinding();
 UdpBinding(const UdpBinding&)=delete;
 bool ready() const;
 bool send(Member,std::span<const unsigned char>);
 std::vector<Datagram> pump();
};
}
namespace tb::rpcn {
#ifdef TB_RPCN_RELAY_OPENSSL
void relay_enter_room(std::span<const unsigned char> title,uint64_t room);
void relay_leave_room(uint64_t room);
void relay_reset();
void relay_revoked(std::span<const unsigned char> body);
#else
inline void relay_enter_room(std::span<const unsigned char>,uint64_t){}
inline void relay_leave_room(uint64_t){}
inline void relay_reset(){}
inline void relay_revoked(std::span<const unsigned char>){}
#endif
}
