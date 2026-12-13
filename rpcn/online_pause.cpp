#include "online_pause.h"
#include <algorithm>
#include <limits>

namespace tb::rpcn::online_pause {
unsigned Coordinator::bit(Member member)const {
    for(unsigned i=0;i<count_;++i)if(members_[i]==member)return 1u<<i;
    return 0;
}
bool Coordinator::begin(const Binding& binding,Member local,std::span<const Member> humans) {
    if(count_ || !binding.session || !binding.room || !binding.round || !binding.roster_revision ||
       !binding.owner || !local || humans.size()<2 || humans.size()>max_participants)return false;
    auto members=members_;
    std::copy(humans.begin(),humans.end(),members.begin());
    std::sort(members.begin(),members.begin()+humans.size());
    if(!members[0] || std::adjacent_find(members.begin(),members.begin()+humans.size())!=members.begin()+humans.size() ||
       std::find(humans.begin(),humans.end(),local)==humans.end() ||
       std::find(humans.begin(),humans.end(),binding.owner)==humans.end())return false;
    binding_=binding;local_=local;members_=members;count_=unsigned(humans.size());
    capability(binding_,local_,version);
    return true;
}
void Coordinator::retire(){*this=Coordinator{};}
Compatibility Coordinator::compatibility()const {
    for(unsigned i=0;i<count_;++i)if((known_&(1u<<i)) && versions_[i]!=version)return Compatibility::incompatible;
    return count_ && known_==all()?Compatibility::compatible:Compatibility::unknown;
}
Phase Coordinator::phase()const {
    if(!count_)return Phase::inactive;
    if(compatibility()==Compatibility::incompatible)return Phase::incompatible;
    if(!enabled_)return Phase::negotiating;
    if(pending_)return pending_->paused?Phase::preparing_pause:Phase::preparing_resume;
    return paused_?Phase::paused:Phase::running;
}
bool Coordinator::capability(const Binding& binding,Member sender,uint16_t peer_version) {
    const auto mask=bit(sender);
    if(!bound(binding) || !mask)return false;
    for(unsigned i=0;i<count_;++i)if(mask==(1u<<i)) {
        // First advertisement is immutable within this binding. A conflicting
        // duplicate cannot retroactively change an active match's decision.
        if(known_&mask)return versions_[i]==peer_version;
        if(enabled_)return false;
        versions_[i]=peer_version;known_|=mask;return true;
    }
    return false;
}
bool Coordinator::activate(const Binding& binding,Member sender) {
    if(!bound(binding) || sender!=binding_.owner || compatibility()!=Compatibility::compatible)return false;
    if(enabled_)return true;
    enabled_=true;activation_acks_=bit(local_);return true;
}
bool Coordinator::activation_ack(const Binding& binding,Member sender) {
    if(!bound(binding) || !owner() || !enabled_ || !bit(sender))return false;
    activation_acks_|=bit(sender);return true;
}
bool Coordinator::can_start()const{return owner() && enabled_ && activation_acks_==all();}

std::optional<Prepare> Coordinator::request(Member sender,const Request& request,Frame target) {
    if(!can_start() || !member(sender) || !bound(request.binding) || request.serial!=serial_ ||
       pending_ || request.paused==paused_ || target<=latest_ || target-latest_>max_lead_frames ||
       serial_==std::numeric_limits<uint64_t>::max())return {};
    Prepare p{binding_,serial_+1,target,request.paused};
    if(stage(binding_.owner,p,latest_)!=Staged::accepted)return {};
    return p;
}
Staged Coordinator::stage(Member sender,const Prepare& p,Frame current) {
    if(!enabled_ || (owner() && !can_start()) || !bound(p.binding) || sender!=binding_.owner || current<latest_)return Staged::rejected;
    if(pending_==p)return Staged::duplicate;
    if(serial_==std::numeric_limits<uint64_t>::max() || p.serial!=serial_+1 || !p.frame ||
       (p.frame>current && p.frame-current>max_lead_frames))return Staged::rejected;
    if(pending_) {
        // Only an owner-authorized later boundary for the same desired state
        // can replace a preparation. Old arrivals/releases then become stale.
        if(p.paused!=pending_->paused || p.frame<=pending_->frame)return Staged::rejected;
    } else if(p.paused==paused_)return Staged::rejected;
    serial_=p.serial;latest_=current;pending_=p;
    arrived_=false;missed_=current>=p.frame;
    arrival_acks_=0;missed_members_=missed_?bit(local_):0;
    missed_frame_=missed_?current:0;
    return missed_?Staged::missed_boundary:Staged::accepted;
}
Arrival Coordinator::advance(Frame frame) {
    if(!enabled_ || frame<latest_)return Arrival::rejected;
    if(pending_ && arrived_)return frame==pending_->frame?Arrival::reached:Arrival::rejected;
    if(pending_ && missed_)return frame==latest_?Arrival::missed_boundary:Arrival::rejected;
    latest_=frame;
    if(!pending_)return Arrival::no_barrier;
    if(frame<pending_->frame)return Arrival::approaching;
    if(frame>pending_->frame) {
        missed_=true;missed_members_|=bit(local_);missed_frame_=frame;
        return Arrival::missed_boundary;
    }
    arrived_=true;arrival_acks_|=bit(local_);return Arrival::reached;
}
bool Coordinator::acknowledge(Member sender,const Prepare& p,Frame reached) {
    if(!owner() || !enabled_ || !member(sender) || pending_!=p || reached!=p.frame ||
       (sender==local_ && !arrived_) || (missed_members_&bit(sender)))return false;
    arrival_acks_|=bit(sender);return true;
}
bool Coordinator::missed(Member sender,const Prepare& p,Frame executed) {
    if(!owner() || !enabled_ || !member(sender) || pending_!=p || executed<p.frame)return false;
    missed_members_|=bit(sender);arrival_acks_&=~bit(sender);
    missed_frame_=std::max(missed_frame_,executed);return true;
}
std::optional<Prepare> Coordinator::reschedule(Frame target) {
    if(!can_start() || !pending_ || !missed_members_ ||
       target<=std::max(latest_,missed_frame_) || target<=pending_->frame ||
       serial_==std::numeric_limits<uint64_t>::max())return {};
    auto p=*pending_;p.serial=serial_+1;p.frame=target;
    if(stage(binding_.owner,p,latest_)!=Staged::accepted)return {};
    return p;
}
std::optional<Prepare> Coordinator::release() {
    if(!can_start() || !pending_ || !arrived_ || missed_ || missed_members_ || arrival_acks_!=all())return {};
    const auto p=*pending_;
    if(!apply_release(binding_.owner,p))return {};
    return p;
}
bool Coordinator::apply_release(Member sender,const Prepare& p) {
    if(!enabled_ || !bound(p.binding) || sender!=binding_.owner || p.serial!=serial_)return false;
    if(!pending_)return released_==p;
    if(pending_!=p || !arrived_ || missed_ ||
       (owner() && (missed_members_ || arrival_acks_!=all())))return false;
    paused_=p.paused;released_=p;pending_.reset();
    arrived_=missed_=false;arrival_acks_=missed_members_=0;missed_frame_=0;
    return true;
}
}
