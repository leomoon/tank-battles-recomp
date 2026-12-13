#include "rpcn/campaign_session.h"
#include <cassert>
using namespace tb::rpcn::campaign;
int main() {
    Descriptor d{123,456,1,2,0,0,{}};d.content[0]=7;
    assert(decode(encode(d))==d);
    ReadyReport report{123,7,2,0,3,Phase::briefing,true,true};
    const auto ready_bytes=encode_ready(report);const auto ready=decode_ready(ready_bytes);
    assert(ready && ready->session==123 && ready->transition==7 && ready->confirmed && ready->mission==3);
    for(unsigned n=0;n<ready_bytes.size();++n)assert(!decode_ready(std::span(ready_bytes).first(n)));
    auto broken=ready_bytes;broken[29]=2;assert(!decode_ready(broken));
    auto retry_report=report;retry_report.phase=Phase::playing;retry_report.retry=true;
    const auto retry_bytes=encode_ready(retry_report);assert(decode_ready(retry_bytes)->retry);
    broken=retry_bytes;broken[29]=8;assert(!decode_ready(broken));
    broken=retry_bytes;broken[29]=4;assert(!decode_ready(broken));
    broken=retry_bytes;broken[28]=unsigned(Phase::briefing);assert(!decode_ready(broken));
    broken=ready_bytes;broken[30]=1;assert(!decode_ready(broken));
    broken=ready_bytes;broken[28]=255;assert(!decode_ready(broken));
    auto bad=encode(d);bad[5]=version+1;assert(!decode(bad));
    bad=encode(d);bad.pop_back();assert(!decode(bad));
    bad=encode(d);bad[6]=4;assert(!decode(bad));
    const std::array<uint8_t,3> native{1,2,3};
    const auto invitation=wrap(d,native);const auto read=unwrap(invitation);
    assert(read && read->descriptor==d && read->native==std::vector<uint8_t>(native.begin(),native.end()));
    bad=invitation;bad.push_back(0);assert(!unwrap(bad));
    auto offer=d;offer.guest=0;assert(decode(encode(offer)));
    Session host,guest;
    assert(!host.open(offer,1,d.content));assert(!host.open(d,3,d.content));
    auto wrong=d.content;wrong[0]=9;assert(!host.open(d,1,wrong));
    assert(host.open(d,1,d.content));assert(guest.open(d,2,d.content));
    assert(host.human_slot(1)==0 && host.human_slot(2)==1 && !host.human_slot(3));
    assert(!host.open(d,1,d.content));assert(!guest.propose(Phase::tanks,Action::advance,5,0,0,0));
    uint64_t tick=1;
    auto transition=[&](Phase phase,Action action=Action::advance) {
        auto c=host.propose(phase,action,tick,0,0,100);assert(c);
        assert(decode_commit(encode_commit(*c))==c);
        auto wire=encode_commit(*c);wire[51]=1;assert(!decode_commit(wire));
        for(unsigned n=0;n<wire.size();++n)assert(!decode_commit(std::span(wire).first(n)));
        auto altered=*c;altered.session++;assert(!guest.stage(altered,1,100));
        altered=*c;altered.transition++;assert(!guest.stage(altered,1,100));
        assert(!guest.stage(*c,2,100));assert(guest.stage(*c,1,100));
        assert(guest.stage(*c,1,200)); // Idempotent receipt, no deadline extension.
        assert(!host.apply(*c,1,tick));assert(!host.ready(3,123,c->transition));
        assert(!host.ready(2,124,c->transition));
        assert(host.ready(2,123,c->transition));assert(guest.ready(1,123,c->transition));
        assert(!host.apply(*c,1,tick+1));assert(!guest.apply(*c,2,tick));
        assert(host.apply(*c,1,tick));assert(guest.apply(*c,1,tick));
        assert(!host.apply(*c,1,tick));assert(!guest.stage(*c,1,200));++tick;
    };
    transition(Phase::tanks);transition(Phase::loading);assert(host.attempt()==1);
    transition(Phase::briefing);transition(Phase::intro);transition(Phase::playing);
    transition(Phase::playing,Action::pause);assert(host.paused() && guest.paused());
    assert(!host.propose(Phase::debrief,Action::advance,tick,0,0,0));
    transition(Phase::playing,Action::resume);assert(!host.paused());
    transition(Phase::loading,Action::retry);assert(host.attempt()==2);
    auto pending=host.propose(Phase::briefing,Action::advance,tick,0,0,100);assert(pending);
    assert(!host.expire(10099));assert(host.expire(10100));assert(host.phase()==Phase::exited);
    assert(!host.ready(2,123,pending->transition));assert(!host.apply(*pending,1,tick));
    assert(host.open(d,1,d.content));
    auto other=d;other.session++;
    guest.close();assert(guest.open(other,2,d.content));assert(!guest.stage(*pending,1,100));
    host.close();guest.close();d.mission=4;
    assert(host.open(d,1,d.content));assert(guest.open(d,2,d.content));
    for(auto to:{Phase::tanks,Phase::loading,Phase::briefing,Phase::intro,Phase::playing,Phase::debrief,Phase::transition}) {
        const auto c=host.propose(to,Action::advance,1,0,4,100);assert(c);
        assert(guest.stage(*c,1,100));assert(host.ready(2,123,c->transition));assert(guest.ready(1,123,c->transition));
        assert(host.apply(*c,1,1));assert(guest.apply(*c,1,1));
    }
    assert(!host.propose(Phase::loading,Action::advance,2,1,1,100)); // +2 is invalid.
    const auto next=host.propose(Phase::loading,Action::advance,2,1,0,100);assert(next);
    assert(guest.stage(*next,1,100));assert(host.ready(2,123,next->transition));assert(guest.ready(1,123,next->transition));
    assert(host.apply(*next,1,2));assert(guest.apply(*next,1,2));
    assert(host.descriptor().chapter==1 && host.descriptor().mission==0 && host.attempt()==2);
    host.close();guest.close();d.chapter=0;d.mission=1;
    assert(host.open(d,1,d.content,Phase::loading));assert(guest.open(d,2,d.content,Phase::loading));
    assert(host.attempt()==1 && host.phase()==Phase::loading);
    auto staged=host.propose(Phase::briefing,Action::advance,0,0,1,0);assert(staged);
    assert(!host.bind_boundary(5));assert(host.ready(2,123,staged->transition));
    const auto bound=host.bind_boundary(5);assert(bound && bound->tick==5);
    assert(guest.stage(*bound,1,0));assert(guest.ready(1,123,bound->transition));
    assert(host.apply(*bound,1,5));assert(guest.apply(*bound,1,5));
    // Walk every mission boundary, with repeated retries and delayed commits.
    // This is lifecycle validation, not a claim of 50-mission gameplay coverage.
    for(bool swap:{false,true}) {
        host.close();guest.close();d.chapter=0;d.mission=0;
        d.host=swap?2:1;d.guest=swap?1:2;
        assert(host.open(d,d.host,d.content,Phase::loading));
        assert(guest.open(d,d.guest,d.content,Phase::loading));
        std::optional<Commit> stale;
        uint64_t boundary=0;
        auto advance=[&](Phase to,Action action,unsigned index) {
            const auto c=host.propose(to,action,boundary,index/5,index%5,0);assert(c);
            assert(guest.stage(*c,d.host,0));
            assert(host.ready(d.guest,d.session,c->transition));assert(guest.ready(d.host,d.session,c->transition));
            assert(host.apply(*c,d.host,boundary));assert(guest.apply(*c,d.host,boundary));
            assert(!guest.stage(*c,d.host,0) && !host.apply(*c,d.host,boundary));
            if(stale)assert(!guest.stage(*stale,d.host,0));
            stale=c;++boundary;
            assert(host.attempt()==guest.attempt());
            assert(host.descriptor().chapter==index/5 && guest.descriptor().mission==index%5);
        };
        for(unsigned index=0;index<50;++index) {
            for(unsigned retry=0;retry<3;++retry) {
                advance(Phase::briefing,Action::advance,index);
                advance(Phase::intro,Action::advance,index);
                advance(Phase::playing,Action::advance,index);
                if(retry<2) {
                    assert(!host.propose(Phase::loading,Action::retry,boundary,(index+1)/5,(index+1)%5,0));
                    advance(Phase::loading,Action::retry,index);
                }
            }
            advance(Phase::debrief,Action::advance,index);
            if(index==49)advance(Phase::exited,Action::cancel,index);
            else {
                assert(!host.propose(Phase::loading,Action::advance,boundary,index/5,index%5,0));
                if(index<48)assert(!host.propose(Phase::loading,Action::advance,boundary,(index+2)/5,(index+2)%5,0));
                advance(Phase::loading,Action::advance,index+1);
            }
        }
        assert(host.phase()==Phase::exited && guest.phase()==Phase::exited);
        assert(host.attempt()==150);
    }
    // Reliable cancellation can arrive during any panel or while paused.
    // Duplicate/stale controls must not affect a subsequently reopened room.
    for(bool swap:{false,true})for(unsigned stop=0;stop<9;++stop) {
        host.close();guest.close();d.chapter=0;d.mission=0;
        d.host=swap?2:1;d.guest=swap?1:2;
        assert(host.open(d,d.host,d.content));assert(guest.open(d,d.guest,d.content));
        uint64_t boundary=1;
        const Phase path[]={Phase::tanks,Phase::loading,Phase::briefing,Phase::intro,
                            Phase::playing,Phase::playing,Phase::playing,Phase::debrief};
        auto apply=[&](Phase to,Action action) {
            auto c=host.propose(to,action,boundary,0,0,100);assert(c);
            assert(!guest.stage(*c,d.guest,100));assert(guest.stage(*c,d.host,100));
            assert(host.ready(d.guest,d.session,c->transition));assert(guest.ready(d.host,d.session,c->transition));
            assert(host.apply(*c,d.host,boundary));assert(guest.apply(*c,d.host,boundary));
            ++boundary;return *c;
        };
        for(unsigned i=0;i<stop;++i)
            apply(path[i],i==5?Action::pause:i==6?Action::resume:Action::advance);
        const auto cancel=apply(Phase::exited,Action::cancel);
        assert(!host.paused() && !guest.paused());
        assert(!host.apply(cancel,d.host,cancel.tick) && !guest.stage(cancel,d.host,100));
        host.close();guest.close();auto fresh=d;++fresh.session;
        assert(host.open(fresh,d.host,d.content));assert(guest.open(fresh,d.guest,d.content));
        assert(!guest.stage(cancel,d.host,100));
        assert(!host.ready(d.guest,d.session,cancel.transition));
        assert(host.phase()==Phase::selection && guest.phase()==Phase::selection);
    }
}
