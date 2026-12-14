#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace tb::rpcn::campaign {
inline constexpr uint16_t version=5;
// 0x57 belongs to the title's native room configuration. Keep Campaign
// metadata in the separate slot used by the original Campaign prototype.
inline constexpr uint16_t room_attribute=0x58;
inline constexpr unsigned controller_capacity=16;
enum class Phase:uint8_t {selection,tanks,loading,briefing,intro,playing,debrief,transition,exited};
enum class Action:uint8_t {advance,pause,resume,retry,cancel};
struct Descriptor {
    uint64_t session=0,room=0;
    uint16_t host=0,guest=0,chapter=0,mission=0;
    std::array<uint8_t,32> content{};
    bool operator==(const Descriptor&)const=default;
};
bool valid(const Descriptor&);
std::vector<uint8_t> encode(const Descriptor&);
std::optional<Descriptor> decode(std::span<const uint8_t>);
// The outer envelope preserves the untouched native attachment as payload.
std::vector<uint8_t> wrap(const Descriptor&,std::span<const uint8_t> native);
struct Invitation {Descriptor descriptor;std::vector<uint8_t> native;};
std::optional<Invitation> unwrap(std::span<const uint8_t>);
bool campaign_envelope(std::span<const uint8_t>);
// Explicitly installed by the Campaign UI adapter. Null keeps the ordinary
// Battle client fail-closed for Campaign invitations, before native loading.
using InvitationValidator=bool(*)(const Descriptor&,std::string_view sender);
void invitation_validator(InvitationValidator);
bool accept_invitation(const Descriptor&,std::string_view sender);

struct Commit {
    uint64_t session=0,room=0,transition=0,tick=0;
    uint32_t attempt=0;
    uint16_t chapter=0,mission=0;
    Phase from=Phase::selection,to=Phase::selection;
    Action action=Action::advance;
    bool operator==(const Commit&)const=default;
};
struct ReadyReport {
    uint64_t session=0,transition=0;
    uint32_t attempt=0;
    uint16_t chapter=0,mission=0;
    Phase phase=Phase::exited;
    bool ready=false,confirmed=false,retry=false;
};
std::vector<uint8_t> encode_ready(const ReadyReport&);
std::optional<ReadyReport> decode_ready(std::span<const uint8_t>);
std::vector<uint8_t> encode_commit(const Commit&);
std::optional<Commit> decode_commit(std::span<const uint8_t>);
// Network readiness is staged here. Only the native ordered execution boundary
// may call apply(); receiving an RPCN notification never changes game phase.
class Session {
    Descriptor descriptor_{};
    uint16_t local_=0;
    Phase phase_=Phase::exited;
    bool paused_=false;
    uint32_t attempt_=0;
    uint64_t consumed_=0,deadline_=0,last_boundary_=0;
    std::optional<Commit> pending_;
    unsigned ready_=0;
public:
    bool open(const Descriptor&,uint16_t local,const std::array<uint8_t,32>& content,Phase initial=Phase::selection);
    void close();
    const Descriptor& descriptor()const{return descriptor_;}
    Phase phase()const{return phase_;}
    bool paused()const{return paused_;}
    uint32_t attempt()const{return attempt_;}
    uint64_t transition()const{return consumed_;}
    uint64_t boundary()const{return last_boundary_;}
    const std::optional<Commit>& pending()const{return pending_;}
    std::optional<Commit> bind_boundary(uint64_t);
    bool host()const{return local_ && local_==descriptor_.host;}
    bool member(uint16_t value)const;
    std::optional<unsigned> human_slot(uint16_t value)const;
    std::optional<Commit> propose(Phase,Action,uint64_t tick,uint16_t chapter,uint16_t mission,uint64_t now);
    bool stage(const Commit&,uint16_t sender,uint64_t now);
    bool ready(uint16_t member,uint64_t session,uint64_t transition);
    bool can_commit()const{return pending_.has_value() && ready_==3;}
    bool apply(const Commit&,uint16_t sender,uint64_t boundary);
    bool expire(uint64_t now);
};
}
