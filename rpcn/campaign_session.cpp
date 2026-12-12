#include "campaign_session.h"
#include <algorithm>
#include <atomic>
#include <limits>
#include <stdexcept>

namespace tb::rpcn::campaign {
namespace {
constexpr std::array<uint8_t,4> magic{'T','B','C','P'};
std::atomic<InvitationValidator> invitation_check{nullptr};
void put(std::vector<uint8_t>& bytes,uint64_t value,unsigned size) {
    for(unsigned n=0;n<size;++n)bytes.push_back(uint8_t(value>>(8*(size-1-n))));
}
uint64_t get(std::span<const uint8_t> bytes,unsigned at,unsigned size) {
    uint64_t value=0;for(unsigned n=0;n<size;++n)value=(value<<8)|bytes[at+n];return value;
}
bool edge(Phase from,Phase to,Action action,bool paused) {
    if(action==Action::cancel)return to==Phase::exited && from!=Phase::exited;
    if(action==Action::pause)return from==Phase::playing && to==from && !paused;
    if(action==Action::resume)return from==Phase::playing && to==from && paused;
    if(action==Action::retry)return (from==Phase::playing || from==Phase::debrief) && to==Phase::loading;
    if(action!=Action::advance || paused)return false;
    switch(from) {
    case Phase::selection:return to==Phase::tanks;
    case Phase::tanks:return to==Phase::selection || to==Phase::loading;
    case Phase::loading:return to==Phase::briefing;
    case Phase::briefing:return to==Phase::intro;
    case Phase::intro:return to==Phase::playing;
    case Phase::playing:return to==Phase::debrief;
    case Phase::debrief:return to==Phase::transition || to==Phase::loading;
    case Phase::transition:return to==Phase::loading;
    default:return false;
    }
}
}
void invitation_validator(InvitationValidator callback){invitation_check.store(callback);}
bool accept_invitation(const Descriptor& d,std::string_view sender) {
    const auto check=invitation_check.load();return valid(d) && check && check(d,sender);
}
bool valid(const Descriptor& d) {
    return d.session && d.room && d.host && d.host!=d.guest && d.chapter<10 && d.mission<5 &&
        std::any_of(d.content.begin(),d.content.end(),[](auto b){return b!=0;});
}
std::vector<uint8_t> encode(const Descriptor& d) {
    if(!valid(d))throw std::invalid_argument("Invalid Campaign session descriptor");
    std::vector<uint8_t> out(magic.begin(),magic.end());put(out,version,2);
    put(out,controller_capacity,1);put(out,2,1);put(out,d.session,8);put(out,d.room,8);
    for(auto value:{d.host,d.guest,d.chapter,d.mission})put(out,value,2);
    out.insert(out.end(),d.content.begin(),d.content.end());return out;
}
bool campaign_envelope(std::span<const uint8_t> bytes) {
    return bytes.size()>=magic.size() && std::equal(magic.begin(),magic.end(),bytes.begin());
}
std::optional<Descriptor> decode(std::span<const uint8_t> bytes) {
    if(bytes.size()!=64 || !campaign_envelope(bytes) || get(bytes,4,2)!=version || bytes[6]!=16 || bytes[7]!=2)return {};
    Descriptor d;d.session=get(bytes,8,8);d.room=get(bytes,16,8);d.host=get(bytes,24,2);d.guest=get(bytes,26,2);
    d.chapter=get(bytes,28,2);d.mission=get(bytes,30,2);std::copy_n(bytes.begin()+32,32,d.content.begin());
    return valid(d)?std::optional{d}:std::nullopt;
}
std::vector<uint8_t> wrap(const Descriptor& d,std::span<const uint8_t> native) {
    if(native.empty() || native.size()>958)throw std::invalid_argument("Invalid native Campaign invitation");
    auto out=encode(d);put(out,native.size(),2);out.insert(out.end(),native.begin(),native.end());return out;
}
std::optional<Invitation> unwrap(std::span<const uint8_t> bytes) {
    if(bytes.size()<67 || bytes.size()>1024)return {};
    const auto d=decode(bytes.first(64));
    if(!d || get(bytes,64,2)!=bytes.size()-66)return {};
    return Invitation{*d,{bytes.begin()+66,bytes.end()}};
}
std::vector<uint8_t> encode_commit(const Commit& c) {
    if(!c.session || !c.room || !c.transition || c.chapter>=10 || c.mission>=5 ||
       unsigned(c.from)>unsigned(Phase::exited) || unsigned(c.to)>unsigned(Phase::exited) ||
       unsigned(c.action)>unsigned(Action::cancel))throw std::invalid_argument("Invalid Campaign transition");
    std::vector<uint8_t> out{'T','B','C','E'};put(out,version,2);put(out,0,2);
    for(auto value:{c.session,c.room,c.transition,c.tick})put(out,value,8);
    put(out,c.attempt,4);put(out,c.chapter,2);put(out,c.mission,2);
    put(out,unsigned(c.from),1);put(out,unsigned(c.to),1);put(out,unsigned(c.action),1);put(out,0,1);
    return out;
}
std::optional<Commit> decode_commit(std::span<const uint8_t> b) {
    if(b.size()!=52 || b[0]!='T' || b[1]!='B' || b[2]!='C' || b[3]!='E' ||
       get(b,4,2)!=version || get(b,6,2) || b[51])return {};
    Commit c{get(b,8,8),get(b,16,8),get(b,24,8),get(b,32,8),uint32_t(get(b,40,4)),
             uint16_t(get(b,44,2)),uint16_t(get(b,46,2)),Phase(b[48]),Phase(b[49]),Action(b[50])};
    try {encode_commit(c);}catch(const std::invalid_argument&){return {};}
    return c;
}
bool Session::member(uint16_t value)const {return value && (value==descriptor_.host || value==descriptor_.guest);}
std::optional<unsigned> Session::human_slot(uint16_t value)const {
    if(!member(value))return {};return value==descriptor_.host?0u:1u;
}
bool Session::open(const Descriptor& d,uint16_t local,const std::array<uint8_t,32>& content,Phase initial) {
    if(phase_!=Phase::exited || (initial!=Phase::selection && initial!=Phase::loading) || !valid(d) || !d.guest || d.content!=content || (local!=d.host && local!=d.guest))return false;
    descriptor_=d;local_=local;phase_=initial;paused_=false;attempt_=initial==Phase::loading?1:0;consumed_=0;last_boundary_=0;deadline_=0;pending_.reset();ready_=0;return true;
}
void Session::close(){descriptor_={};local_=0;phase_=Phase::exited;paused_=false;attempt_=0;consumed_=0;pending_.reset();ready_=0;deadline_=0;}
std::optional<Commit> Session::propose(Phase to,Action action,uint64_t tick,uint16_t chapter,uint16_t mission,uint64_t now) {
    if(!host() || pending_ || consumed_==std::numeric_limits<uint64_t>::max())return {};
    const bool loading=to==Phase::loading;
    if(loading && attempt_==std::numeric_limits<uint32_t>::max())return {};
    Commit c{descriptor_.session,descriptor_.room,consumed_+1,tick,attempt_+unsigned(loading),chapter,mission,phase_,to,action};
    return stage(c,local_,now)?std::optional{c}:std::nullopt;
}
bool Session::stage(const Commit& c,uint16_t sender,uint64_t now) {
    if(sender!=descriptor_.host || !member(local_) || c.session!=descriptor_.session || c.room!=descriptor_.room || c.tick<last_boundary_ ||
       consumed_==UINT64_MAX || (c.to==Phase::loading && attempt_==UINT32_MAX) ||
       c.transition!=consumed_+1 || c.from!=phase_ || c.chapter>=10 || c.mission>=5 ||
       !edge(c.from,c.to,c.action,paused_))return false;
    if(c.attempt!=attempt_+unsigned(c.to==Phase::loading) ||
       (c.action==Action::retry && (c.chapter!=descriptor_.chapter || c.mission!=descriptor_.mission)))return false;
    const bool changed=c.chapter!=descriptor_.chapter || c.mission!=descriptor_.mission;
    if(changed && c.from!=Phase::selection && c.from!=Phase::transition && c.from!=Phase::debrief)return false;
    if(changed && (c.from==Phase::transition || c.from==Phase::debrief) && c.chapter*5+c.mission!=descriptor_.chapter*5+descriptor_.mission+1)return false;
    if(c.from==Phase::debrief && c.to==Phase::loading && c.action==Action::advance && !changed)return false;
    if(pending_)return *pending_==c;
    pending_=c;ready_=local_==descriptor_.host?1:2;
    deadline_=now>UINT64_MAX-10000?UINT64_MAX:now+10000;return true;
}
bool Session::ready(uint16_t who,uint64_t session,uint64_t transition) {
    if(!pending_ || !member(who) || session!=descriptor_.session || transition!=pending_->transition)return false;
    ready_|=who==descriptor_.host?1:2;return true;
}
std::optional<Commit> Session::bind_boundary(uint64_t tick) {
    if(!host() || !can_commit() || tick<last_boundary_)return {};
    pending_->tick=tick;return pending_;
}
bool Session::apply(const Commit& c,uint16_t sender,uint64_t boundary) {
    if(sender!=descriptor_.host || !can_commit() || *pending_!=c || c.tick!=boundary)return false;
    phase_=c.to;attempt_=c.attempt;consumed_=c.transition;last_boundary_=c.to==Phase::loading?0:boundary;descriptor_.chapter=c.chapter;descriptor_.mission=c.mission;
    if(c.action==Action::pause)paused_=true;
    else if(c.action==Action::resume || c.to!=Phase::playing)paused_=false;
    pending_.reset();ready_=0;deadline_=0;return true;
}
bool Session::expire(uint64_t now) {
    if(!pending_ || now<deadline_)return false;
    close();return true;
}
}

namespace tb::rpcn::campaign {
std::vector<uint8_t> encode_ready(const ReadyReport& r) {
    if(!r.session || r.chapter>=10 || r.mission>=5 || r.phase>=Phase::exited || ((r.confirmed || r.retry) && !r.ready) ||
       (r.retry && r.phase!=Phase::playing && r.phase!=Phase::debrief))
        throw std::invalid_argument("Invalid Campaign readiness");
    std::vector<uint8_t> out{'T','B','C','R'};put(out,r.session,8);put(out,r.attempt,4);put(out,r.transition,8);
    put(out,r.chapter,2);put(out,r.mission,2);put(out,unsigned(r.phase),1);
    put(out,unsigned(r.ready)|(unsigned(r.confirmed)<<1)|(unsigned(r.retry)<<2),1);put(out,0,2);return out;
}
std::optional<ReadyReport> decode_ready(std::span<const uint8_t> b) {
    if(b.size()!=32 || get(b,0,4)!=0x54424352 || b[28]>=unsigned(Phase::exited) || b[29]>7 || get(b,30,2))return {};
    ReadyReport r{get(b,4,8),get(b,16,8),uint32_t(get(b,12,4)),uint16_t(get(b,24,2)),uint16_t(get(b,26,2)),Phase(b[28]),bool(b[29]&1),bool(b[29]&2),bool(b[29]&4)};
    try{encode_ready(r);}catch(const std::invalid_argument&){return {};}
    return r;
}
}
