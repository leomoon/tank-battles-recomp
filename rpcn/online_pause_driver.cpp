#include "online_pause_driver.h"
#include <algorithm>
#include <limits>

namespace tb::rpcn::online_pause {
namespace {
Prepare preparation(const Record& r){return {r.binding,r.serial,r.frame,r.paused};}
Record record(Kind kind,const Prepare& p,Frame observed=0){return {kind,p.binding,p.serial,p.frame,observed,0,p.paused};}
}
bool Driver::open(const Binding& binding,Member local,std::span<const Member> humans,Frame lead) {
    if(!lead || lead>max_lead_frames || !coordinator_.begin(binding,local,humans))return false;
    local_=local;lead_=lead;return true;
}
void Driver::retire(){*this=Driver{};}
bool Driver::emit(const Record& r,const Sender& send) {
    if(failed_)return false;
    auto& previous=outgoing_[unsigned(r.kind)-1];
    if(previous==r)return true;
    const auto result=send(r,false);
    if(result==Queued::rejected || result==Queued::full){failed_=true;return false;}
    previous=r;return true;
}
void Driver::prepared(const Prepare& p,const Sender& send) {
    if(deferred_release_ && deferred_release_->serial<p.serial)deferred_release_.reset();
    if(owner_release_ && owner_release_->serial<p.serial)owner_release_.reset();
    emit(record(Kind::prepare,p),send);
}
void Driver::missed_boundary(Frame observed,const Sender& send) {
    const auto pending=coordinator_.pending();if(!pending)return;
    if(!coordinator_.owner()){emit(record(Kind::missed,*pending,observed),send);return;}
    if(observed>std::numeric_limits<Frame>::max()-lead_){failed_=true;return;}
    if(const auto next=coordinator_.reschedule(observed+lead_))prepared(*next,send);
    else failed_=true;
}
void Driver::settle(const Sender& send) {
    if(failed_)return;
    auto& c=coordinator_;
    if(!c.enabled() && c.compatibility()==Compatibility::compatible) {
        if(c.owner()) {
            if(c.activate(c.binding(),local_))emit({Kind::activate,c.binding()},send);
        } else if(activation_ && c.activate(activation_->binding,c.binding().owner)) {
            emit({Kind::activation_ack,c.binding()},send);activation_.reset();
        }
    }
    if(deferred_release_ && !c.owner()) {
        if(c.apply_release(c.binding().owner,preparation(*deferred_release_)) || deferred_release_->serial<c.serial())
            deferred_release_.reset();
    }
    if(c.owner() && !owner_release_) {
        // Do not unfreeze the owner before its reliable send succeeds. A failed
        // or stalled send leaves its real coordinator at the prepared barrier.
        auto checked=c;
        if(const auto release=checked.release()) {
            owner_release_=record(Kind::release,*release);
            emit(*owner_release_,send);
        }
    }
}
void Driver::poll(std::span<const Received> incoming,std::span<const SendResult> results,const Sender& send) {
    auto& c=coordinator_;
    if(c.phase()==Phase::inactive || failed_)return;
    emit({Kind::capability,c.binding(),0,0,0,version,false},send);
    for(const auto& result:results) {
        if(result.record.binding!=c.binding())continue;
        if(owner_release_==result.record) {
            if(!result.success){failed_=true;return;}
            if(!c.apply_release(c.binding().owner,preparation(result.record))){failed_=true;return;}
            owner_release_.reset();
        } else if(!result.success) {
            const auto kind=result.record.kind;
            const bool negotiation=kind==Kind::capability || kind==Kind::activate || kind==Kind::activation_ack;
            const bool obsolete=negotiation?c.enabled():result.record.serial<c.serial() ||
                (result.record.serial==c.serial() && !c.pending());
            if(!obsolete){failed_=true;return;}
        }
    }
    for(const auto& received:incoming) {
        const auto& r=received.record;const auto sender=received.sender;
        if(!valid(r) || r.binding!=c.binding() || !c.member(sender))continue;
        switch(r.kind) {
        case Kind::capability:c.capability(r.binding,sender,r.capability);break;
        case Kind::activate:
            if(sender==c.binding().owner && !c.owner()) {
                activation_=r;
                if(c.enabled())emit({Kind::activation_ack,c.binding()},send);
            }
            break;
        case Kind::activation_ack:c.activation_ack(r.binding,sender);break;
        case Kind::request: {
            const auto latest=std::max(c.latest_frame(),r.observed);
            if(latest>std::numeric_limits<Frame>::max()-lead_ || latest-c.latest_frame()>max_lead_frames-lead_)break;
            if(const auto p=c.request(sender,{r.binding,r.serial,r.paused},latest+lead_))prepared(*p,send);
            break;
        }
        case Kind::prepare: {
            const auto staged=c.stage(sender,preparation(r),c.latest_frame());
            if(staged==Staged::missed_boundary)missed_boundary(c.latest_frame(),send);
            if(staged==Staged::accepted && deferred_release_ && deferred_release_->serial<c.serial())deferred_release_.reset();
            break;
        }
        case Kind::arrived:c.acknowledge(sender,preparation(r),r.observed);break;
        case Kind::missed:
            if(c.missed(sender,preparation(r),r.observed))missed_boundary(std::max(c.latest_frame(),r.observed),send);
            break;
        case Kind::release:
            if(sender==c.binding().owner && !c.owner()) {
                if(!c.apply_release(sender,preparation(r)) &&
                   (r.serial==c.serial() || (c.serial()!=std::numeric_limits<uint64_t>::max() && r.serial==c.serial()+1)))
                    deferred_release_=r;
            }
            break;
        }
    }
    settle(send);
}
void Driver::retry(const Sender& send) {
    if(failed_)return;
    const auto& c=coordinator_;
    for(const auto& r:outgoing_)if(r) {
        bool needed=false;
        switch(r->kind) {
        case Kind::capability:needed=!c.enabled();break;
        case Kind::activate:needed=c.owner() && !c.can_start();break;
        case Kind::activation_ack:needed=false;break; // Stock reliable delivery owns retries.
        case Kind::request:needed=!c.pending() && r->serial==c.serial() && r->paused!=c.paused();break;
        case Kind::prepare:case Kind::arrived:case Kind::missed:
            needed=c.pending() && r->serial==c.pending()->serial && r->frame==c.pending()->frame;break;
        case Kind::release:needed=owner_release_==r;break;
        }
        if(!needed)continue;
        const auto result=send(*r,true);
        if(result==Queued::rejected || result==Queued::full){failed_=true;return;}
    }
}

bool Driver::request(bool paused,const Sender& send) {
    auto& c=coordinator_;
    if(failed_ || !c.enabled() || c.pending() || paused==c.paused())return false;
    if(c.owner()) {
        if(c.latest_frame()>std::numeric_limits<Frame>::max()-lead_)return false;
        const auto p=c.request(local_,{c.binding(),c.serial(),paused},c.latest_frame()+lead_);
        if(!p)return false;
        prepared(*p,send);return !failed_;
    }
    return emit({Kind::request,c.binding(),c.serial(),0,c.latest_frame(),0,paused},send);
}
Admission Driver::admit(Frame frame,const Sender& send) {
    if(failed_ || !coordinator_.enabled())return Admission::parked;
    auto& c=coordinator_;const auto arrival=c.advance(frame);
    if(arrival==Arrival::missed_boundary){missed_boundary(c.latest_frame(),send);return Admission::parked;}
    if(arrival==Arrival::rejected)return Admission::parked;
    if(arrival==Arrival::reached && c.pending() && !c.owner())emit(record(Kind::arrived,*c.pending(),c.pending()->frame),send);
    settle(send);
    if(failed_ || (c.pending() && arrival==Arrival::reached))return Admission::parked;
    return c.paused()?Admission::frozen:Admission::run;
}
}
