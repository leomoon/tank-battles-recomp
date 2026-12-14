#pragma once
#include "online_pause.h"
#include <vector>

namespace tb::rpcn::online_pause {
inline constexpr uint32_t magic=0x54425032; // TBP2, separate from Campaign TBP1.
inline constexpr unsigned wire_size=64,incoming_limit=32,outgoing_limit=8;
enum class Kind:uint8_t {capability=1,activate,activation_ack,request,prepare,arrived,missed,release};
struct Record {
    Kind kind=Kind::capability;
    Binding binding;
    uint64_t serial=0;
    Frame frame=0,observed=0;
    uint16_t capability=0;
    bool paused=false;
    bool operator==(const Record&)const=default;
};
bool valid(const Record&);
std::optional<std::array<uint8_t,wire_size>> encode(const Record&);
std::optional<Record> decode(std::span<const uint8_t>);
struct Received {Member sender=0;Record record;};
struct SendResult {Record record;bool success=false;};
enum class Queued {rejected,queued,duplicate,full};

// Bounded queues only. Matching2 owns the single asynchronous send and supplies
// the real notification sender; these records never execute guest callbacks.
class Mailbox {
    Binding binding_{};
    Member local_=0;
    std::array<Member,max_participants> members_{};
    unsigned count_=0,history_next_=0;
    std::vector<Received> incoming_;
    std::vector<Record> outgoing_;
    std::vector<SendResult> results_;
    std::optional<Record> sending_;
    std::array<std::optional<Record>,outgoing_limit> history_{};
    bool member(Member)const;
    bool permitted(Member,const Record&,bool outgoing)const;
public:
    bool open(const Binding&,Member local,std::span<const Member> humans);
    void close();
    bool opened()const{return count_!=0;}
    const Binding& binding()const{return binding_;}
    Queued receive(Member authenticated_sender,std::span<const uint8_t>);
    Queued queue(const Record&,bool retry=false);
    std::optional<Record> next_send();
    void complete(bool success);
    std::vector<Received> take_received();
    std::vector<SendResult> take_results();
    unsigned queued()const{return unsigned(outgoing_.size());}
    bool sending()const{return sending_.has_value();}
};
}
