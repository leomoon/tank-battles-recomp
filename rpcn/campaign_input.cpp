#include "campaign_input.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>

namespace tb::rpcn::campaign::input {
namespace {
void put(std::span<uint8_t> out,unsigned offset,uint64_t value,unsigned size) {
    for(unsigned n=0;n<size;++n)out[offset+n]=uint8_t(value>>(8*(size-n-1)));
}
uint64_t get(std::span<const uint8_t> b,unsigned at,unsigned size) {
    uint64_t value=0;for(unsigned n=0;n<size;++n)value=(value<<8)|b[at+n];return value;
}
bool valid(const Metadata& m) {
    const auto dt=std::bit_cast<float>(m.delta);
    return m.session && (m.pause.serial || !m.pause.paused) && std::isfinite(dt) && dt>=0 && dt<=0.25f &&
        (!m.transition || (m.transition->session==m.session &&
         m.transition->attempt==uint64_t(m.attempt)+unsigned(m.transition->to==Phase::loading) && m.transition->tick==m.tick));
}
}
std::array<uint8_t,metadata_size> encode(const Metadata& m) {
    if(!valid(m))throw std::invalid_argument("Invalid Campaign input metadata");
    std::array<uint8_t,metadata_size> out{};
    put(out,0,m.session,8);put(out,8,m.attempt,4);put(out,12,m.tick,8);put(out,20,m.delta,4);
    put(out,24,m.transition?1:0,4);
    for(unsigned slot=0;slot<slots;++slot)put(out,28+slot*4,m.generations[slot],4);
    if(m.transition) {const auto bytes=encode_commit(*m.transition);std::copy(bytes.begin(),bytes.end(),out.begin()+92);}
    put(out,144,m.pause.serial,4);put(out,148,m.pause.paused,1);
    return out;
}
std::optional<Metadata> decode(std::span<const uint8_t> b) {
    if(b.size()!=metadata_size || get(b,24,4)>1)return {};
    Metadata m;m.session=get(b,0,8);m.attempt=get(b,8,4);m.tick=get(b,12,8);m.delta=get(b,20,4);
    for(unsigned slot=0;slot<slots;++slot)m.generations[slot]=get(b,28+slot*4,4);
    if(get(b,24,4)) {m.transition=decode_commit(b.subspan(92,52));if(!m.transition)return {};}
    else if(std::any_of(b.begin()+92,b.begin()+144,[](auto value){return value!=0;}))return {};
    if(get(b,148,1)>1 || get(b,149,3))return {};
    m.pause={uint32_t(get(b,144,4)),bool(get(b,148,1))};
    return valid(m)?std::optional{m}:std::nullopt;
}
void FrameGate::begin(uint64_t session,uint32_t attempt,const std::array<uint32_t,slots>& generations,PauseState pause) {
    session_=session;attempt_=attempt;generations_=generations;seen_=false;last_=0;tick_=0;pause_=pause;
}
bool FrameGate::accept(uint32_t frame,const Metadata& m,uint16_t sender,uint16_t host) {
    if(!host || sender!=host || !session_ || !valid(m) || m.session!=session_ || m.attempt!=attempt_ ||
       m.generations!=generations_ ||
       (m.pause!=pause_ && (pause_.serial==UINT32_MAX || m.pause.serial!=pause_.serial+1 || m.pause.paused==pause_.paused)) ||
       (seen_ && (uint32_t(frame-last_)==0 || uint32_t(frame-last_)>=0x80000000u || m.tick<tick_)))return false;
    seen_=true;last_=frame;tick_=m.tick;pause_=m.pause;return true;
}
}
