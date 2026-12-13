#include "online_pause_transport.h"
#include <algorithm>
#include <utility>

namespace tb::rpcn::online_pause {
namespace {
uint64_t get(std::span<const uint8_t> bytes,unsigned offset,unsigned size) {
    uint64_t result=0;
    for(unsigned i=0;i<size;++i)result=(result<<8)|bytes[offset+i];
    return result;
}
void put(std::span<uint8_t> bytes,unsigned offset,uint64_t value,unsigned size) {
    for(unsigned i=0;i<size;++i)bytes[offset+i]=uint8_t(value>>(8*(size-1-i)));
}
bool owner_record(Kind kind){return kind==Kind::activate || kind==Kind::prepare || kind==Kind::release;}
}
bool valid(const Record& r) {
    if(!r.binding.session || !r.binding.room || !r.binding.round || !r.binding.roster_revision || !r.binding.owner)return false;
    const auto kind=unsigned(r.kind);
    if(kind<unsigned(Kind::capability) || kind>unsigned(Kind::release))return false;
    if(r.kind==Kind::capability)return !r.serial && !r.frame && !r.observed && !r.paused;
    if(r.capability)return false;
    if(r.kind==Kind::activate || r.kind==Kind::activation_ack)return !r.serial && !r.frame && !r.observed && !r.paused;
    if(r.kind==Kind::request)return !r.frame; // Observed admission lets the owner account for an ahead-of-owner requester.
    if(!r.serial || !r.frame)return false;
    if(r.kind==Kind::arrived)return r.observed==r.frame;
    if(r.kind==Kind::missed)return r.observed>=r.frame;
    return !r.observed;
}
std::optional<std::array<uint8_t,wire_size>> encode(const Record& r) {
    if(!valid(r))return {};
    std::array<uint8_t,wire_size> bytes{};
    put(bytes,0,magic,4);put(bytes,4,version,2);bytes[6]=uint8_t(r.kind);bytes[7]=r.paused;
    put(bytes,8,r.binding.session,8);put(bytes,16,r.binding.room,8);
    put(bytes,24,r.binding.round,4);put(bytes,28,r.binding.roster_revision,4);
    put(bytes,32,r.binding.owner,2);put(bytes,34,r.capability,2);
    put(bytes,36,r.serial,8);put(bytes,44,r.frame,8);put(bytes,52,r.observed,8);
    return bytes;
}
std::optional<Record> decode(std::span<const uint8_t> bytes) {
    if(bytes.size()!=wire_size || get(bytes,0,4)!=magic || get(bytes,4,2)!=version || bytes[7]>1 || get(bytes,60,4))return {};
    Record r{Kind(bytes[6]),{get(bytes,8,8),get(bytes,16,8),uint32_t(get(bytes,24,4)),
                          uint32_t(get(bytes,28,4)),Member(get(bytes,32,2))},
             get(bytes,36,8),get(bytes,44,8),get(bytes,52,8),uint16_t(get(bytes,34,2)),bool(bytes[7])};
    return valid(r)?std::optional(r):std::nullopt;
}
bool Mailbox::member(Member member)const {
    return std::find(members_.begin(),members_.begin()+count_,member)!=members_.begin()+count_;
}
bool Mailbox::permitted(Member sender,const Record& r,bool outgoing)const {
    if(!opened() || r.binding!=binding_ || !member(sender) || !valid(r))return false;
    if(owner_record(r.kind))return sender==binding_.owner;
    if(r.kind==Kind::capability)return true;
    // Requests and barrier reports go to the owner; the owner's local action
    // is handled directly by its coordinator instead of a network loopback.
    return outgoing?sender!=binding_.owner:local_==binding_.owner && sender!=binding_.owner;
}
bool Mailbox::open(const Binding& binding,Member local,std::span<const Member> humans) {
    Coordinator checked;
    if(opened() || !checked.begin(binding,local,humans))return false;
    binding_=binding;local_=local;count_=unsigned(humans.size());
    std::copy(checked.participants().begin(),checked.participants().end(),members_.begin());
    return true;
}
void Mailbox::close(){*this=Mailbox{};}
Queued Mailbox::receive(Member sender,std::span<const uint8_t> bytes) {
    const auto r=decode(bytes);
    if(!r || sender==local_ || !permitted(sender,*r,false))return Queued::rejected;
    const auto old=std::find_if(incoming_.begin(),incoming_.end(),[&](const auto& item){
        return item.sender==sender && item.record.kind==r->kind && item.record.serial==r->serial;
    });
    if(old!=incoming_.end())return old->record==*r?Queued::duplicate:Queued::rejected;
    if(incoming_.size()>=incoming_limit)return Queued::full;
    incoming_.push_back({sender,*r});return Queued::queued;
}
Queued Mailbox::queue(const Record& r,bool retry) {
    if(!permitted(local_,r,true))return Queued::rejected;
    if(sending_==r || std::find(outgoing_.begin(),outgoing_.end(),r)!=outgoing_.end())return Queued::duplicate;
    if(!retry && std::any_of(history_.begin(),history_.end(),[&](const auto& old){return old==r;}))return Queued::duplicate;
    if(outgoing_.size()>=outgoing_limit)return Queued::full;
    outgoing_.push_back(r);return Queued::queued;
}
std::optional<Record> Mailbox::next_send() {
    if(sending_ || outgoing_.empty())return {};
    sending_=outgoing_.front();outgoing_.erase(outgoing_.begin());return sending_;
}
void Mailbox::complete(bool success) {
    if(!sending_)return;
    history_[history_next_++%history_.size()]=sending_;
    if(results_.size()==outgoing_limit)results_.erase(results_.begin());
    results_.push_back({*sending_,success});sending_.reset();
}
std::vector<Received> Mailbox::take_received(){return std::exchange(incoming_,{});}
std::vector<SendResult> Mailbox::take_results(){return std::exchange(results_,{});}
}
