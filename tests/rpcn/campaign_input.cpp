#include "rpcn/campaign_input.h"
#include <cassert>
#include <bit>
#include <limits>
#include <stdexcept>
using namespace tb::rpcn::campaign;
int main() {
    input::Metadata m;m.session=123;m.attempt=1;m.delta=std::bit_cast<uint32_t>(1.f/60);
    for(unsigned i=0;i<16;++i)m.generations[i]=i+1;
    assert(input::decode(input::encode(m))==m);
    auto wire=input::encode(m);
    for(unsigned n=0;n<wire.size();++n)assert(!input::decode(std::span(wire).first(n)));
    wire[27]=2;assert(!input::decode(wire));wire=input::encode(m);wire.back()=1;assert(!input::decode(wire));
    wire=input::encode(m);wire[20]=0x7f;wire[21]=0xc0;assert(!input::decode(wire));
    input::FrameGate gate;gate.begin(123,1,m.generations);
    assert(!gate.accept(0,m,2,1));assert(gate.accept(0,m,1,1));assert(!gate.accept(0,m,1,1));
    auto changed=m;changed.attempt=2;assert(!gate.accept(1,changed,1,1));
    changed=m;changed.generations[15]++;assert(!gate.accept(1,changed,1,1));
    changed=m;changed.session++;assert(!gate.accept(1,changed,1,1));
    assert(gate.accept(2,m,1,1));assert(!gate.accept(1,m,1,1));
    gate.begin(123,1,m.generations);assert(gate.accept(UINT32_MAX,m,1,1));assert(gate.accept(0,m,1,1));
    assert(!gate.accept(UINT32_MAX,m,1,1));
    // Both members request through the owner; only the owner's ordered frame
    // carries the applied pause state. Duplicates cannot toggle it again.
    gate.begin(123,1,m.generations);
    auto paused=m;paused.pause={1,true};assert(input::decode(input::encode(paused))==paused);
    assert(!gate.accept(1,paused,2,1));assert(gate.accept(1,paused,1,1));
    assert(gate.accept(2,paused,1,1));assert(!gate.accept(3,m,1,1));
    auto resumed=m;resumed.pause={2,false};assert(gate.accept(3,resumed,1,1));
    auto invalid=resumed;invalid.pause={4,true};assert(!gate.accept(4,invalid,1,1));
    invalid=resumed;invalid.pause={3,false};assert(!gate.accept(4,invalid,1,1));
    wire=input::encode(resumed);wire[148]=2;assert(!input::decode(wire));
    wire=input::encode(resumed);wire[149]=1;assert(!input::decode(wire));
    m.transition=Commit{123,456,1,0,1,0,0,Phase::briefing,Phase::intro,Action::advance};
    assert(input::decode(input::encode(m))==m);
    m.transition->to=Phase::loading;m.transition->action=Action::retry;m.transition->attempt=2;
    assert(input::decode(input::encode(m))==m);
    m.transition->session++;
    bool rejected=false;try{input::encode(m);}catch(const std::invalid_argument&){rejected=true;}assert(rejected);
}
