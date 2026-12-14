#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace tb::rpcn::online_pause {
using Member=uint16_t;
using Frame=uint64_t;
// Version 2 permits request.observed; version 1 rejects that field.
inline constexpr uint16_t version=2;
inline constexpr unsigned max_participants=4;
inline constexpr Frame max_lead_frames=600;

struct Binding {
    uint64_t session=0,room=0;
    uint32_t round=0,roster_revision=0;
    Member owner=0;
    bool operator==(const Binding&)const=default;
};
struct Request {
    Binding binding;
    uint64_t serial=0;
    bool paused=false;
};
struct Prepare {
    Binding binding;
    uint64_t serial=0;
    Frame frame=0;
    bool paused=false;
    bool operator==(const Prepare&)const=default;
};
enum class Compatibility {unknown,compatible,incompatible};
enum class Phase {inactive,negotiating,incompatible,running,preparing_pause,paused,preparing_resume};
enum class Staged {rejected,accepted,duplicate,missed_boundary};
enum class Arrival {rejected,no_barrier,approaching,reached,missed_boundary};

// Pure title-thread contract. The caller supplies authenticated Matching2 member
// IDs, never controller/CPU slots. Frames are native admission boundaries extended
// monotonically within one round; a render counter is not an admission boundary.
// Once a preparation reaches its boundary, admission beyond it must remain
// parked until release or an owner-authorized reschedule; UI/transport still run.
// There is no clock, socket, guest-memory access or timeout-driven release here.
class Coordinator {
    Binding binding_{};
    Member local_=0;
    std::array<Member,max_participants> members_{};
    std::array<uint16_t,max_participants> versions_{};
    unsigned count_=0,known_=0,activation_acks_=0,arrival_acks_=0,missed_members_=0;
    bool enabled_=false,paused_=false,arrived_=false,missed_=false;
    uint64_t serial_=0;
    Frame latest_=0,missed_frame_=0;
    std::optional<Prepare> pending_,released_;
    unsigned bit(Member)const;
    unsigned all()const{return (1u<<count_)-1;}
    bool bound(const Binding& value)const{return count_ && value==binding_;}
public:
    bool begin(const Binding&,Member local,std::span<const Member> humans);
    void retire();
    const Binding& binding()const{return binding_;}
    std::span<const Member> participants()const{return {members_.data(),count_};}
    bool owner()const{return count_ && local_==binding_.owner;}
    bool member(Member value)const{return bit(value)!=0;}
    Compatibility compatibility()const;
    Phase phase()const;
    bool capability(const Binding&,Member authenticated_sender,uint16_t peer_version);
    bool activate(const Binding&,Member authenticated_owner);
    bool activation_ack(const Binding&,Member authenticated_sender);
    bool can_start()const;
    bool enabled()const{return enabled_;}
    uint64_t serial()const{return serial_;}
    Frame latest_frame()const{return latest_;}
    bool paused()const{return paused_;}
    bool hold()const{return paused_ || (pending_ && (arrived_ || missed_));}
    const std::optional<Prepare>& pending()const{return pending_;}

    std::optional<Prepare> request(Member authenticated_sender,const Request&,Frame target);
    Staged stage(Member authenticated_owner,const Prepare&,Frame current);
    Arrival advance(Frame);
    bool acknowledge(Member authenticated_sender,const Prepare&,Frame reached);
    bool missed(Member authenticated_sender,const Prepare&,Frame already_executed);
    std::optional<Prepare> reschedule(Frame target);
    std::optional<Prepare> release();
    bool apply_release(Member authenticated_owner,const Prepare&);
};
}
