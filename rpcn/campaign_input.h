#pragma once
#include "campaign_session.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace tb::rpcn::campaign::input {
inline constexpr uint8_t battle_tag=0xff,campaign_tag=0x21;
inline constexpr uint32_t compact_vtable=0xa78a68;
inline constexpr unsigned header_size=0x2c,data_offset=0x30,record_size=8;
inline constexpr unsigned battle_slots=4,slots=16,battle_payload=36;
inline constexpr unsigned metadata_offset=data_offset+slots*record_size;
inline constexpr unsigned metadata_size=8+4+8+4+4+slots*4+52+8;
inline constexpr unsigned allocation=metadata_offset+metadata_size;
inline constexpr unsigned payload=allocation-header_size;
static_assert(allocation==328 && payload==284);
struct PauseState {
    uint32_t serial=0;
    bool paused=false;
    bool operator==(const PauseState&)const=default;
};
struct Metadata {
    uint64_t session=0,tick=0;
    uint32_t attempt=0,delta=0;
    std::array<uint32_t,slots> generations{};
    std::optional<Commit> transition;
    PauseState pause;
    bool operator==(const Metadata&)const=default;
};
std::array<uint8_t,metadata_size> encode(const Metadata&);
std::optional<Metadata> decode(std::span<const uint8_t>);
class FrameGate {
    uint64_t session_=0;
    uint32_t attempt_=0,last_=0;
    uint64_t tick_=0;
    bool seen_=false;
    std::array<uint32_t,slots> generations_{};
    PauseState pause_;
public:
    void begin(uint64_t session,uint32_t attempt,const std::array<uint32_t,slots>& generations,PauseState pause={});
    bool accept(uint32_t frame,const Metadata&,uint16_t sender,uint16_t host);
};
}
